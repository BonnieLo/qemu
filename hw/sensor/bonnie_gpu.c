#include "qemu/osdep.h"
#include "hw/i2c/i2c.h"
#include "qom/object.h"
#include "qemu/module.h"

// 1. 定義裝置名稱與 Object 類型
#define TYPE_BONNIE_GPU "bonnie_gpu"
OBJECT_DECLARE_SIMPLE_TYPE(BonnieGPUState, BONNIE_GPU)

// 2. 宣告您專屬的硬體結構體 (類似 C++ 的 Class)
struct BonnieGPUState {
    I2CSlave parent_obj; // 繼承自 I2C Slave
    
    /* ===== 內部硬體暫存器狀態 ===== */
    uint8_t temp_core;   // GPU 核心溫度
    uint8_t temp_hbm;    // HBM 記憶體溫度
    uint8_t power_watts; // 功耗 (瓦)
    
    /* ===== I2C 狀態機用 ===== */
    uint8_t current_register; // 紀錄 BMC 想要讀取哪一個 Offset
};

// 3. I2C 讀取事件 (BMC 傳送 Read 時觸發)
static uint8_t bonnie_gpu_rx(I2CSlave *i2c)
{
    BonnieGPUState *s = BONNIE_GPU(i2c);
    
    /* 根據 BMC 剛剛要求的 Register Offset 回傳資料 */
    switch (s->current_register) {
        case 0x00: return 0xBB;             // Device ID: 回傳 '0xBB' 代表 Bonnie
        case 0x01: return s->temp_core;     // 回傳核心溫度
        case 0x02: return s->temp_hbm;      // 回傳 HBM 溫度
        case 0x03: return s->power_watts;   // 回傳功耗
        default:   return 0xFF;             // 不存在的 Register 回傳 0xFF (沒東西)
    }
}

// 4. I2C 寫入事件 (BMC 傳送 Write 準備指定 Address Offset 時觸發)
static int bonnie_gpu_tx(I2CSlave *i2c, uint8_t data)
{
    BonnieGPUState *s = BONNIE_GPU(i2c);
    
    /* BMC 透過 Write 來告訴我們他接下來想讀哪個 Register */
    s->current_register = data;
    return 0; // 回傳 0 表示成功 ACK 接收
}

// 5. 晶片通電初始化 (Realize)
static void bonnie_gpu_realize(DeviceState *dev, Error **errp)
{
    BonnieGPUState *s = BONNIE_GPU(dev);
    
    /* 在這裡設定這顆晶片出廠時的預設值 */
    s->temp_core = 65;   // 預設 65 度
    s->temp_hbm = 70;    // 預設 70 度
    s->power_watts = 250; // 預設 250 瓦
}

// 6. 硬體類別註冊綁定
static void bonnie_gpu_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    I2CSlaveClass *k = I2C_SLAVE_CLASS(klass);

    k->recv = bonnie_gpu_rx;     // 綁定 Receive 邏輯
    k->send = bonnie_gpu_tx;     // 綁定 Send 邏輯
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
