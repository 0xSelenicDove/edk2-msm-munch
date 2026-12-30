/*
 * genii2c - NCI packets over a Qualcomm GENI serial engine in I2C mode (polled FIFO).
 *
 * No Windows headers and no direct hardware access: the caller supplies the register functions,
 * so test_genii2c.c can run this code against a simulated engine and chip.
 * Register layout and values: Linux i2c-qcom-geni.c, proven on the phone by MunchNfcDxe.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NCI_HEADER_LEN  3U
#define NCI_MAX_PACKET  (NCI_HEADER_LEN + 255U)

typedef enum {
    I2C_OK = 0,
    I2C_NO_ANSWER,          // the chip did not acknowledge: absent, off or asleep
    I2C_BUS_ERROR,
    I2C_TIMEOUT,
    I2C_BAD_LENGTH,
    I2C_BAD_PACKET,         // the bytes read cannot be an NCI packet
    I2C_WRONG_FIRMWARE,     // the engine is not set up for I2C
    I2C_FIFO_DISABLED
} I2C_RESULT;

typedef struct {
    void     *Context;
    uint32_t (*Read)(void *Context, uint32_t Offset);
    void     (*Write)(void *Context, uint32_t Offset, uint32_t Value);
    uint64_t (*NowUs)(void *Context);
    void     (*PauseUs)(void *Context, uint32_t Us);
} I2C_OPS;

typedef struct {
    I2C_OPS  Ops;
    uint8_t  Address;
    uint32_t TxDepth;       // words
    uint32_t LastIrq;       // engine state at the last failure, for the log
    uint32_t LastStatus;
} I2C_BUS;

// Set the engine up as a 100 kHz master.  Its clocks must be running.
I2C_RESULT I2cInit(I2C_BUS *Bus, const I2C_OPS *Ops, uint8_t Address);

I2C_RESULT I2cWrite(I2C_BUS *Bus, const uint8_t *Data, size_t Length);
I2C_RESULT I2cRead(I2C_BUS *Bus, uint8_t *Data, size_t Length);

// Write one packet.  The chip may be asleep and miss the first tries, so repeat while it does not answer.
I2C_RESULT NciWritePacket(I2C_BUS *Bus, const uint8_t *Packet, size_t Length);

// Read one packet; call it only while the chip's interrupt pin is high.  Length is 0 on failure.
I2C_RESULT NciReadPacket(I2C_BUS *Bus, uint8_t Packet[NCI_MAX_PACKET], size_t *Length);

const char *I2cResultText(I2C_RESULT Result);

#ifdef __cplusplus
}
#endif
