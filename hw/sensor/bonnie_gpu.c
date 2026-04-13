#include "qemu/osdep.h"
#include "hw/i2c/i2c.h"
#include "qom/object.h"
#include "qemu/module.h"

// 1. Define Device Name and Object Type
#define TYPE_BONNIE_GPU "bonnie_gpu"
OBJECT_DECLARE_SIMPLE_TYPE(BonnieGPUState, BONNIE_GPU)

enum BonnieSMBusState{   
    SMBUS_STATE_IDLE,
    SMBUS_STATE_READ,
    SMBUS_STATE_WRITE,
};

// 2. Declare custom hardware state structure
struct BonnieGPUState {
    I2CSlave parent_obj; // Inherit from I2C Slave
    
    /* ===== Internal Hardware Register State ===== */
    uint8_t temp_core;   // GPU Core Temperature
    uint8_t temp_hbm;    // HBM Memory Temperature
    uint8_t power_watts; // Power Consumption (Watts)
    
    /* ===== I2C State Machine Tracking ===== */
    uint8_t current_register; // Track the targeted offset/command from BMC
    enum BonnieSMBusState state;
    uint8_t mctp_buf[256];
    uint32_t mctp_buf_idx;
};

// 3. I2C Read Event (Triggered when BMC issues a Read)
static uint8_t bonnie_gpu_rx(I2CSlave *i2c)
{
    BonnieGPUState *s = BONNIE_GPU(i2c);

    if (s->state == SMBUS_STATE_READ) {
        // Hardcode Testing: Length=4 bytes, Data=[0x11, 0x22, 0x33, 0x44], PEC=0xAA
        uint8_t mock_mctp_response[] = {4, 0x11, 0x22, 0x33, 0x44, 0xAA};
        uint8_t ret = 0xFF;

        if (s->mctp_buf_idx < sizeof(mock_mctp_response)) {
            ret = mock_mctp_response[s->mctp_buf_idx];
        }
        s->mctp_buf_idx++;
        
        //fprintf(stderr, "[Bonnie Rx] Output MCTP offset %d -> 0x%02X\n", s->mctp_buf_idx - 1, ret);
        return ret;
    }
    
    /* Return data based on the requested Register Offset */
    switch (s->current_register) {
        case 0x00: return 0xBB;             // Device ID: Return '0xBB' for Bonnie
        case 0x01: return s->temp_core;     // Core Temperature
        case 0x02: return s->temp_hbm;      // HBM Temperature
        case 0x03: return s->power_watts;   // Power Consumption
        default:   return 0xFF;             // Unimplemented registers return 0xFF
    }
}

static int bonnie_gpu_event(I2CSlave *i2c, enum i2c_event event)
{
    BonnieGPUState *s = BONNIE_GPU(i2c);
    
    switch (event) {
        case I2C_START_RECV: // Repeated Start signal for Reading
            s->state = SMBUS_STATE_READ;
            s->mctp_buf_idx = 0;
            break;
        case I2C_START_SEND: // Start signal for Writing
            s->state = SMBUS_STATE_IDLE;
            s->mctp_buf_idx = 0;
            break;
        case I2C_FINISH:     // Stop signal, transaction finished
            s->state = SMBUS_STATE_IDLE;
            break;
        default:
            break;
    }
    return 0;
}

// 4. I2C Write Event (Triggered when BMC writes data/offsets)
static int bonnie_gpu_tx(I2CSlave *i2c, uint8_t data)
{
    BonnieGPUState *s = BONNIE_GPU(i2c);

    if (s->mctp_buf_idx == 0) {
        s->current_register = data;  // 🌟 Unconditionally latch the BMC offset or command
        if (data == 0x0F) {
            s->state = SMBUS_STATE_WRITE;
            fprintf(stderr, "[Bonnie Tx] Detected MCTP Command (0x0F)!\n");
        } else {
            s->state = SMBUS_STATE_IDLE; // Ignore or implement other commands later
            fprintf(stderr, "[Bonnie Tx] Warning: Unknown Command: 0x%02X\n", data);
        }
        s->mctp_buf_idx++; 
        return 0; // ACK
    } 
    else if (s->state == SMBUS_STATE_WRITE) {
        // MCTP Payload Write Buffer
        if (s->mctp_buf_idx < sizeof(s->mctp_buf)) {
            s->mctp_buf[s->mctp_buf_idx] = data;
            s->mctp_buf_idx++;
        }
        return 0; // ACK
    }

    return 0; // Preemptively ACK everything else for defensive design
}

// 5. Device Initialization (Realize)
static void bonnie_gpu_realize(DeviceState *dev, Error **errp)
{
    BonnieGPUState *s = BONNIE_GPU(dev);
    
    /* Set default factory values */
    s->temp_core = 65;    // Default 65 C
    s->temp_hbm = 70;     // Default 70 C
    s->power_watts = 250; // Default 250 W
    s->state = SMBUS_STATE_IDLE;
    s->mctp_buf_idx = 0;
}

// 6. Hardware Class Registration
static void bonnie_gpu_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    I2CSlaveClass *k = I2C_SLAVE_CLASS(klass);

    k->recv = bonnie_gpu_rx;          // Bind Receive Logic
    k->send = bonnie_gpu_tx;          // Bind Send Logic
    k->event = bonnie_gpu_event;      // Bind Event Logic
    dc->realize = bonnie_gpu_realize; // Bind Initialization Logic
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

// Register this C file as a legitimate QEMU device
type_init(bonnie_gpu_register_types)
