/* Host test of mdtcore.c */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "mdtcore.h"

#define BASE  0x8BB00000U
#define SIZE  0x02500000U

static uint8_t   mFile[52 + 4 * 32];
static MDT_IMAGE mImage;

static void Put(uint32_t At, uint32_t Value) { memcpy(mFile + At, &Value, 4); }

static void Program(uint32_t I, uint32_t Address, uint32_t FileSize, uint32_t MemorySize, uint32_t Flags)
{
    uint32_t At = 52 + 32 * I;

    Put(At, 1); Put(At + 12, Address); Put(At + 16, FileSize); Put(At + 20, MemorySize); Put(At + 24, Flags);
}

static void Reset(void)
{
    memset(mFile, 0, sizeof(mFile));
    memcpy(mFile, "\x7f" "ELF\x01\x01", 6);
    Put(28, 52);
    mFile[44] = 4;
    // 0: the ELF header itself (not loaded), 1: hashes, 2 and 3: the program
    Program(1, 0x90000000U, 0x1000, 0x1000, 2U << 24);
    Program(2, 0x8A000000U, 0x800, 0x1000, 1U << 27);
    Program(3, 0x8A002000U, 0, 0x234, 1U << 27);
}

static bool Parse(void) { return MdtParse(mFile, sizeof(mFile), BASE, SIZE, &mImage); }

int main(void)
{
    Reset();
    assert(Parse() && mImage.Count == 2 && mImage.ImageSize == 0x3000);
    assert(mImage.Segments[0].FileIndex == 2 && mImage.Segments[0].Offset == 0 && mImage.Segments[0].FileSize == 0x800);
    assert(mImage.Segments[1].FileIndex == 3 && mImage.Segments[1].Offset == 0x2000);

    Program(2, BASE + 0x1000, 0x800, 0x1000, 0);                 // fixed address
    Program(3, BASE + 0x2000, 0, 0x10, 0);
    assert(Parse() && mImage.Segments[0].Offset == 0x1000);
    Program(3, BASE - 0x1000, 0, 0x10, 0);                       // below the memory
    assert(!Parse());

    Reset(); Program(3, 0x8A000000U + SIZE - 0x10, 0, 0x11, 1U << 27); assert(!Parse());
    Reset(); Program(3, 0x8A002000U, 0, 0xFFFFFFFFU, 1U << 27);        assert(!Parse());
    Reset(); Program(2, 0x8A000000U, 0x1001, 0x1000, 1U << 27);        assert(!Parse());
    Reset(); mFile[44] = 5;                                            assert(!Parse());
    Reset(); mFile[4] = 2;                                             assert(!Parse());
    Reset(); assert(!MdtParse(mFile, 51, BASE, SIZE, &mImage));
    puts("mdtcore: ok");
    return 0;
}
