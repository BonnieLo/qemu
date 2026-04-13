#include "qemu/osdep.h"
#include "hw/i2c/i2c.h"
#include "qom/object.h"
#include "qemu/module.h"

// 1. 定義裝置名稱與 Object 類型
#define TYPE_BONNIE_GPU "bonnie_gpu"
OBJECT_DECLARE_SIMPLE_TYPE(BonnieGPUState, BONNIE_GPU)

enum BonnieSMBusState{   
    SMBUS_STATE_IDLE,
    SMBUS_STATE_READ,
    SMBUS_STATE_WRITE,
};
// 2. 宣告您專屬的硬體結構體 (類似 C++ 的 Class)
struct BonnieGPUState {
    I2CSlave parent_obj; // 繼承自 I2C Slave
    
    /* ===== 內部硬體暫存器狀態 ===== */
    uint8_t temp_core;   // GPU 核心溫度
    uint8_t temp_hbm;    // HBM 記憶體溫度
    uint8_t power_watts; // 功耗 (瓦)
    
    /* ===== I2C 狀態機用 ===== */
    uint8_t current_register; // 紀錄 BMC 想要讀取哪一個 Offset
    enum BonnieSMBusState state;
    uint8_t mctp_buf[256];
    uint32_t mctp_buf_idx;
};

// 3. I2C 讀取事件 (BMC 傳送 Read 時觸發)
static uint8_t bonnie_gpu_rx(I2CSlave *i2c)
{
    BonnieGPUState *s = BONNIE_GPU(i2c);

    // [QEMU Aspeed I2C 防禦設計] 
    // 當遭遇連續 Tx/Rx 指令時，QEMU Aspeed 控制器可能不會發送 I2C_START_RECV。
    // 如果我們目前是寫入模式，但又突然被呼叫了 RX，且我們才剛收到 0x0F (也就是 idx=1)，
    // 我們必須要「自己體會」這是 Repeated Start 並強制切換到 READ 狀態！
    if (s->state == SMBUS_STATE_WRITE && s->mctp_buf_idx == 1) {
        s->state = SMBUS_STATE_READ;
        s->mctp_buf_idx = 0; // 重置讀取計數
        fprintf(stderr, "[Bonnie Rx] Hit QEMU missing-start bug, forced switch to READ state!\n");
    }

    if(s->state == SMBUS_STATE_READ){
        //Hardcode Testing: Length=4 bytes, Data=[0x08, 0x11, 0x22, 0x33], PEC=0xAA
        uint8_t mock_mctp_response[] = {4, 0x11, 0x22, 0x33, 0x44, 0xAA};
        uint8_t ret = 0xFF;

        if(s->mctp_buf_idx < sizeof(mock_mctp_response)){
            ret = mock_mctp_response[s->mctp_buf_idx];
        }
        s->mctp_buf_idx++;
        fprintf(stderr, "[Bonnie Rx] BMC is reading byte offset %d, returning 0x%02X\n", s->mctp_buf_idx-1, ret);
        return ret;
    }
    
    /* 根據 BMC 剛剛要求的 Register Offset 回傳資料 */
    switch (s->current_register) {
        case 0x00: return 0xBB;             // Device ID: 回傳 '0xBB' 代表 
        // Bonnie
        case 0x01: return s->temp_core;     // 回傳核心溫度
        case 0x02: return s->temp_hbm;      // 回傳 HBM 溫度
        case 0x03: return s->power_watts;   // 回傳功耗
        default:   return 0xFF;             // 不存在的 Register 回傳 0xFF (沒東西)
    }
}

static int bonnie_gpu_event(I2CSlave *i2c, enum i2c_event event){
    BonnieGPUState *s = BONNIE_GPU(i2c);
    fprintf(stderr, "[Bonnie Event] Received I2C Event: %d\n", event); // 觀察 I2C 時序
    switch (event) {
        case I2C_START_RECV: // 收到 Start 訊號
            if(s->state == SMBUS_STATE_WRITE && s->mctp_buf_idx == 1){
                s->state = SMBUS_STATE_READ;
            } else if(s->current_register == 0x0F){
                s->state = SMBUS_STATE_READ;
            }

            s->mctp_buf_idx = 0;
            break;
        case I2C_START_SEND: // 收到 Start 訊號
            s->state = SMBUS_STATE_IDLE;
            s->mctp_buf_idx = 0;
            break;
        case I2C_FINISH: // 收到 Stop 訊號
            s->state = SMBUS_STATE_IDLE;
            break;
        default:
            break;
    }
    return 0;
}

// 4. I2C 寫入事件 (BMC 傳送 Write 準備指定 Address Offset 時觸發)
static int bonnie_gpu_tx(I2CSlave *i2c, uint8_t data)
{
    BonnieGPUState *s = BONNIE_GPU(i2c);
    fprintf(stderr, "[Bonnie Tx] Called with data: 0x%02x, state: %d, idx: %d\n", data, s->state, s->mctp_buf_idx);

    if (s->mctp_buf_idx == 0) {
        s->current_register = data;  // 🌟 無條件記住 BMC 要求的 Offset 或 Command
        if(data == 0x0F){
            s->state = SMBUS_STATE_WRITE;
            fprintf(stderr, "[Bonnie Tx] Detected MCTP Command (0x0F)!\n");
        } else {
            s->state = SMBUS_STATE_IDLE; // 其他指令我們可以選擇忽略或實作
            fprintf(stderr, "[Bonnie Tx] Received Unknown Command: 0x%02X\n", data);
        }
        s->mctp_buf_idx++; 
        return 0; // ACK
    } 
    else if (s->state == SMBUS_STATE_WRITE) {
        // MCTP Payload Write...
        if(s->mctp_buf_idx < sizeof(s->mctp_buf)){
            s->mctp_buf[s->mctp_buf_idx] = data;
            s->mctp_buf_idx++;
        }
        return 0; // ACK
    }

    return 0; // 其他狀態也預設回傳 ACK 以符合防禦性編寫
}

// 5. 晶片通電初始化 (Realize)
static void bonnie_gpu_realize(DeviceState *dev, Error **errp)
{
    BonnieGPUState *s = BONNIE_GPU(dev);
    
    /* 在這裡設定這顆晶片出廠時的預設值 */
    s->temp_core = 65;   // 預設 65 度
    s->temp_hbm = 70;    // 預設 70 度
    s->power_watts = 250; // 預設 250 瓦
    s->state = SMBUS_STATE_IDLE;
    s->mctp_buf_idx = 0;
}

// 6. 硬體類別註冊綁定
static void bonnie_gpu_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    I2CSlaveClass *k = I2C_SLAVE_CLASS(klass);

    k->recv = bonnie_gpu_rx;     // 綁定 Receive 邏輯
    k->send = bonnie_gpu_tx;     // 綁定 Send 邏輯
    k->event = bonnie_gpu_event;
    dc->realize = bonnie_gpu_realize; // 綁定初始化邏輯
}

static const TypeInfo bonnie_gpu_info = {
    .name          = TYPE_BONNIE_GPU,
    .parent        = TYPE_I2C_SLAVE,
    .instance_size = sizeof(BonnieGPUState),
    .class_init    = bonnie_gpu_class_init,
};

static void bonnie_gpu_register_types(void)
{
    type_register_static(&bonnie_gpu_info);
}

// 告訴 QEMU 編譯系統，把這支 C 語言檔案註冊成一個真正的 Device
type_init(bonnie_gpu_register_types)
