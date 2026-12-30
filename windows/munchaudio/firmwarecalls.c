/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * firmwarecalls - see firmwarecalls.h
 *
 * Sequences: Linux qcom_scm-smc.c, qcom_aoss.c, cmd-db.c, rpmh-rsc.c and lgs3137's elish-audio.
 */
#include "firmwarecalls.h"
#include "../munchuart/filelog.h"

void SmcCall(ULONG64 Registers[8]);

#define SCM_PAS(Command)      (0x42000000ULL | (2U << 8) | (Command))   // interruptible 64-bit SiP call, service 2
#define SCM_INIT_IMAGE        SCM_PAS(1U)
#define SCM_MEM_SETUP         SCM_PAS(2U)
#define SCM_AUTH_AND_RESET    SCM_PAS(5U)
#define SCM_SHUTDOWN          SCM_PAS(6U)
#define SCM_IS_SUPPORTED      SCM_PAS(7U)
#define SCM_SERVICE_PAS       2U
#define SCM_SIP_CALL(S, C)    (0x02000000ULL | ((S) << 8) | (C))        // how a call is named in a question
#define SCM_IS_AVAILABLE      (0x40000000ULL | SCM_SIP_CALL(6U, 1U))
#define SCM_ARGS_VALUE        1U
#define SCM_ARGS_THREE        3U
#define SCM_ARGS_VALUE_BUFFER (2U | (2U << 6))
#define SCM_INTERRUPTED       1
#define SCM_BUSY              (-12)
#define SCM_BUSY_WAIT_MS      30U
#define SCM_BUSY_RETRIES      20U
#define SCM_RESUME_LIMIT      100000U
#define PAS_ADSP              1U
#define PAS_MODEM             4U
#define PAS_VIDEO             9U
#define PAS_CDSP              18U

#define AOSS_BASE             0x0C300000ULL
#define AOSS_SIZE             0x400U
#define IPCC_BASE             0x00408000ULL
#define IPCC_SIZE             0x1000U
#define IPCC_SEND             0x0CU
#define IPCC_AOP              0U

#define QMP_MAGIC             0x00U
#define QMP_VERSION           0x04U
#define QMP_THEIR_LINK        0x0CU
#define QMP_THEIR_LINK_ACK    0x10U
#define QMP_THEIR_CHANNEL     0x14U
#define QMP_THEIR_CHANNEL_ACK 0x18U
#define QMP_OUR_LINK          0x24U
#define QMP_OUR_LINK_ACK      0x28U
#define QMP_OUR_CHANNEL       0x2CU
#define QMP_OUR_CHANNEL_ACK   0x30U
#define QMP_OUR_BOX_SIZE      0x34U
#define QMP_OUR_BOX           0x38U
#define QMP_MAGIC_VALUE       0x4D41494CU
#define QMP_UP                0x0000FFFFU
#define QMP_MESSAGE_SIZE      64U
#define QMP_TIMEOUT_MS        1000U

#define COMMAND_DB_BASE       0x80860000ULL
#define COMMAND_DB_SIZE       0x20000U
#define COMMAND_DB_MAGIC      0x0C0330DBU
#define COMMAND_DB_GROUPS     8U
#define COMMAND_DB_DATA       144U
#define COMMAND_DB_ENTRY      24U
#define RAIL_MAX_LEVELS       16U
#define RAIL_LEVEL_TURBO      384U

#define RSC_BASE              0x18220000ULL
#define RSC_SIZE              0x10000U
#define RSC_IRQ_STATUS        0xD04U
#define RSC_IRQ_CLEAR         0xD08U
#define TCS_BASE              0xD00U            // the first active slot
#define TCS_WAIT              (TCS_BASE + 0x10U)
#define TCS_CONTROL           (TCS_BASE + 0x14U)
#define TCS_STATUS            (TCS_BASE + 0x18U)
#define TCS_ENABLE            (TCS_BASE + 0x1CU)
#define TCS_COMMAND(I)        (TCS_BASE + 0x30U + 20U * (I))
#define TCS_ACTIVE_MODE       (1U << 16)
#define TCS_TRIGGER           (1U << 24)
#define TCS_WRITE_WAITED      0x00010108U
#define TCS_POLL_US           50U
#define TCS_POLLS             2000U
#define RAIL_COUNT            2U

static volatile UCHAR *mAoss;
static volatile UCHAR *mIpcc;
static volatile UCHAR *mRsc;
static ULONG           mRailAddress[RAIL_COUNT];
static ULONG           mRailTurbo[RAIL_COUNT];

static LONG ScmOnce(ULONG64 Function, ULONG ArgInfo, const ULONG64 Args[3], ULONG64 *Answer)
{
    ULONG64 Registers[8] = { 0 };
    ULONG64 Session = 0;
    ULONG64 Command = Function;
    ULONG   I;

    for (I = 0; I < SCM_RESUME_LIMIT; I++) {
        Registers[0] = Command;
        Registers[1] = ArgInfo;
        Registers[2] = Args[0];
        Registers[3] = Args[1];
        Registers[4] = Args[2];
        Registers[5] = 0;
        Registers[6] = Session;
        Registers[7] = 0;
        SmcCall(Registers);
        if ((LONG)Registers[0] != SCM_INTERRUPTED) {
            break;
        }
        Command = Registers[0];
        Session = Registers[6];
    }
    if (I != 0) {
        LogF("secure firmware: resumed %lu times", I);
    }
    *Answer = Registers[1];
    return (LONG)Registers[0];
}

static bool Scm(PCSTR Name, ULONG64 Function, ULONG ArgInfo, ULONG64 A, ULONG64 B, ULONG64 C, ULONG64 *Answer)
{
    const ULONG64 Args[3] = { A, B, C };
    LONG          Result = SCM_BUSY;
    ULONG         I;

    LogF("secure firmware: %s ...", Name);
    *Answer = 0;
    for (I = 0; I < SCM_BUSY_RETRIES; I++) {
        Result = ScmOnce(Function, ArgInfo, Args, Answer);
        if (Result != SCM_BUSY) {
            break;
        }
        SleepMs(SCM_BUSY_WAIT_MS);
    }
    LogF("secure firmware: %s = %ld, answer 0x%llx", Name, Result, *Answer);
    return Result == 0;
}

// Questions only.  On munch "supported" came back as 0 for the ADSP (2026-12-30), and the working drivers for this chip
// never ask, so nothing depends on the answers: the check of the image header decides.
void PasLogSupport(void)
{
    static const ULONG Commands[] = { 1, 2, 5, 6, 7 };
    static const ULONG Processors[] = { PAS_ADSP, PAS_MODEM, PAS_VIDEO, PAS_CDSP };
    ULONG64            Answer;
    ULONG              I;

    for (I = 0; I < ARRAYSIZE(Commands); I++) {
        LogF("is loader call %lu available?", Commands[I]);
        (void)Scm("call available", SCM_IS_AVAILABLE, SCM_ARGS_VALUE, SCM_SIP_CALL(SCM_SERVICE_PAS, Commands[I]), 0, 0,
                  &Answer);
    }
    for (I = 0; I < ARRAYSIZE(Processors); I++) {
        LogF("is processor %lu supported?", Processors[I]);
        (void)Scm("processor supported", SCM_IS_SUPPORTED, SCM_ARGS_VALUE, Processors[I], 0, 0, &Answer);
    }
}

bool PasInitImage(ULONG64 MetadataAddress)
{
    ULONG64 Answer;

    return Scm("check the image header", SCM_INIT_IMAGE, SCM_ARGS_VALUE_BUFFER, PAS_ADSP, MetadataAddress, 0, &Answer) &&
           Answer == 0;
}

bool PasSetupMemory(ULONG64 Address, ULONG Size)
{
    ULONG64 Answer;

    return Scm("set up the memory", SCM_MEM_SETUP, SCM_ARGS_THREE, PAS_ADSP, Address, Size, &Answer) && Answer == 0;
}

bool PasStart(void)
{
    ULONG64 Answer;

    return Scm("check the image and start", SCM_AUTH_AND_RESET, SCM_ARGS_VALUE, PAS_ADSP, 0, 0, &Answer) && Answer == 0;
}

bool PasShutdown(void)
{
    ULONG64 Answer;

    return Scm("shut down", SCM_SHUTDOWN, SCM_ARGS_VALUE, PAS_ADSP, 0, 0, &Answer) && Answer == 0;
}

/* --- power controller mailbox --- */

static void QmpKick(void)
{
    __dsb(_ARM64_BARRIER_SY);
    RegWrite(mIpcc, IPCC_SEND, IPCC_AOP << 16);
}

static bool QmpWait(ULONG Offset, ULONG Value)
{
    ULONG64 End = NowMs() + QMP_TIMEOUT_MS;

    while (RegRead(mAoss, Offset) != Value) {
        if (NowMs() > End) {
            return RegRead(mAoss, Offset) == Value;
        }
        SleepMs(1);
    }
    return true;
}

static bool QmpConnect(ULONG *Box)
{
    ULONG Size = RegRead(mAoss, QMP_OUR_BOX_SIZE);

    *Box = RegRead(mAoss, QMP_OUR_BOX);
    if (RegRead(mAoss, QMP_MAGIC) != QMP_MAGIC_VALUE || RegRead(mAoss, QMP_VERSION) != 1 ||
        Size < QMP_MESSAGE_SIZE + 4 || *Box < QMP_OUR_BOX + 4 || (*Box & 3) != 0 || *Box >= AOSS_SIZE ||
        Size > AOSS_SIZE - *Box) {
        LogF("AOP: mailbox not found (magic 0x%08x, box 0x%x size 0x%x)", RegRead(mAoss, QMP_MAGIC), *Box, Size);
        return false;
    }
    if (RegRead(mAoss, QMP_OUR_LINK) == QMP_UP && RegRead(mAoss, QMP_OUR_LINK_ACK) == QMP_UP &&
        RegRead(mAoss, QMP_OUR_CHANNEL) == QMP_UP && RegRead(mAoss, QMP_OUR_CHANNEL_ACK) == QMP_UP &&
        RegRead(mAoss, QMP_THEIR_CHANNEL) == QMP_UP) {
        return true;
    }
    RegWrite(mAoss, QMP_THEIR_LINK_ACK, RegRead(mAoss, QMP_THEIR_LINK));
    RegWrite(mAoss, QMP_OUR_LINK, QMP_UP);
    QmpKick();
    if (!QmpWait(QMP_OUR_LINK_ACK, QMP_UP)) {
        return false;
    }
    RegWrite(mAoss, QMP_OUR_CHANNEL, QMP_UP);
    QmpKick();
    if (!QmpWait(QMP_THEIR_CHANNEL, QMP_UP)) {
        return false;
    }
    RegWrite(mAoss, QMP_THEIR_CHANNEL_ACK, QMP_UP);
    QmpKick();
    return QmpWait(QMP_OUR_CHANNEL_ACK, QMP_UP);
}

bool PowerTellAop(bool On)
{
    DECLSPEC_ALIGN(4) CHAR Text[QMP_MESSAGE_SIZE] = { 0 };
    static const CHAR      OnText[] = "{class: image, res: load_state, name: adsp, val: on}";
    static const CHAR      OffText[] = "{class: image, res: load_state, name: adsp, val: off}";
    ULONG                  Box;
    ULONG                  I;
    bool                   Taken;

    if (On) {
        RtlCopyMemory(Text, OnText, sizeof(OnText));
    } else {
        RtlCopyMemory(Text, OffText, sizeof(OffText));
    }
    if (!QmpConnect(&Box) || RegRead(mAoss, Box) != 0) {
        LogF("AOP: no connection");
        return false;
    }
    for (I = 0; I < QMP_MESSAGE_SIZE; I += 4) {
        RegWrite(mAoss, Box + 4 + I, *(const ULONG *)(Text + I));
    }
    RegWrite(mAoss, Box, QMP_MESSAGE_SIZE);
    QmpKick();
    Taken = QmpWait(Box, 0);
    LogF("AOP: ADSP %s, %s", On ? "on" : "off", Taken ? "accepted" : "NO ANSWER");
    return Taken;
}

/* --- supply votes --- */

// The command table lists the levels that a rail supports; a vote is the position in that list.
static bool ReadRail(const UCHAR *Table, const CHAR Name[8], ULONG *Address, ULONG *Turbo)
{
    ULONG Group;

    for (Group = 0; Group < COMMAND_DB_GROUPS; Group++) {
        const USHORT *Header = (const USHORT *)(Table + 8 + 16 * Group);
        ULONG         Entries = COMMAND_DB_DATA + Header[1];
        ULONG         I;

        if (Header[0] == 0 || Entries + (ULONG)Header[3] * COMMAND_DB_ENTRY > COMMAND_DB_SIZE) {
            continue;
        }
        for (I = 0; I < Header[3]; I++) {
            const UCHAR  *Entry = Table + Entries + I * COMMAND_DB_ENTRY;
            ULONG         Count = *(const USHORT *)(Entry + 20) / 2;
            ULONG         Data = COMMAND_DB_DATA + Header[2] + *(const USHORT *)(Entry + 22);
            ULONG         Level;

            if (RtlCompareMemory(Entry, Name, 8) != 8) {
                continue;
            }
            if (Count > RAIL_MAX_LEVELS || Data + 2 * Count > COMMAND_DB_SIZE) {
                return false;
            }
            *Address = *(const ULONG *)(Entry + 16);
            for (Level = 0; Level < Count; Level++) {
                if (*(const USHORT *)(Table + Data + 2 * Level) >= RAIL_LEVEL_TURBO) {
                    *Turbo = Level;
                    return *Address != 0;
                }
            }
            return false;
        }
    }
    return false;
}

static bool ReadRails(void)
{
    static const CHAR Names[RAIL_COUNT][9] = { "lcx.lvl", "lmx.lvl" };
    volatile UCHAR   *Mapped = MapReservedRam(COMMAND_DB_BASE, COMMAND_DB_SIZE);
    const UCHAR      *Table = (const UCHAR *)Mapped;
    bool              Found;

    if (Mapped == NULL) {
        return false;
    }
    Found = *(const ULONG *)(Table + 4) == COMMAND_DB_MAGIC &&
            ReadRail(Table, Names[0], &mRailAddress[0], &mRailTurbo[0]) &&
            ReadRail(Table, Names[1], &mRailAddress[1], &mRailTurbo[1]);
    Unmap(Mapped, COMMAND_DB_SIZE);
    LogF("rails: %s, lcx 0x%x level %lu, lmx 0x%x level %lu", Found ? "found" : "NOT FOUND", mRailAddress[0],
         mRailTurbo[0], mRailAddress[1], mRailTurbo[1]);
    return Found;
}

bool PowerVoteRails(bool On)
{
    ULONG Control;
    ULONG I;
    bool  Done = false;

    if (RegRead(mRsc, TCS_STATUS) == 0) {
        LogF("rails: the voting slot is busy");
        return false;
    }
    RegWrite(mRsc, RSC_IRQ_CLEAR, 1);
    for (I = 0; I < RAIL_COUNT; I++) {
        RegWrite(mRsc, TCS_COMMAND(I), TCS_WRITE_WAITED);
        RegWrite(mRsc, TCS_COMMAND(I) + 4, mRailAddress[I]);
        RegWrite(mRsc, TCS_COMMAND(I) + 8, On ? mRailTurbo[I] : 0);
    }
    RegWrite(mRsc, TCS_WAIT, (1U << RAIL_COUNT) - 1);
    RegWrite(mRsc, TCS_ENABLE, (1U << RAIL_COUNT) - 1);
    Control = RegRead(mRsc, TCS_CONTROL) & ~(TCS_TRIGGER | TCS_ACTIVE_MODE);
    RegWrite(mRsc, TCS_CONTROL, Control);
    RegWrite(mRsc, TCS_CONTROL, Control | TCS_ACTIVE_MODE);
    RegWrite(mRsc, TCS_CONTROL, Control | TCS_ACTIVE_MODE | TCS_TRIGGER);
    for (I = 0; I < TCS_POLLS && !Done; I++) {
        KeStallExecutionProcessor(TCS_POLL_US);
        Done = (RegRead(mRsc, RSC_IRQ_STATUS) & 1) != 0;
    }
    if (Done) {
        RegWrite(mRsc, RSC_IRQ_CLEAR, 1);
        RegWrite(mRsc, TCS_CONTROL, Control);
        RegWrite(mRsc, TCS_ENABLE, 0);
    }
    LogF("rails: %s, %s", On ? "on" : "vote removed", Done ? "done" : "NO ANSWER");
    return Done;
}

bool PowerOpen(void)
{
    mAoss = MapDevice(AOSS_BASE, AOSS_SIZE);
    mIpcc = MapDevice(IPCC_BASE, IPCC_SIZE);
    mRsc = MapDevice(RSC_BASE, RSC_SIZE);
    return mAoss != NULL && mIpcc != NULL && mRsc != NULL && ReadRails();
}

void PowerClose(void)
{
    Unmap(mAoss, AOSS_SIZE);
    Unmap(mIpcc, IPCC_SIZE);
    Unmap(mRsc, RSC_SIZE);
    mAoss = NULL;
    mIpcc = NULL;
    mRsc = NULL;
}
