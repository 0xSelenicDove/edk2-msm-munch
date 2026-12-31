/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * wave - the part of the sound device that exchanges sound with Windows: one filter with one stream each for the
 * speakers and the microphone (48 kHz, 16 bit, stereo) and for both sides of a Bluetooth headset (8 kHz, 16 bit, mono).
 *
 * Adapted from lgs3137's elish-audio and nishant713's pipa-audio (BSD-2-Clause-Patent).
 */
#include "miniports.h"

#define SAMPLE_BITS         16U
#define MIN_BUFFER_SIZE     (4U * PAGE_SIZE)
#define MAX_BUFFER_SIZE     (16U * PAGE_SIZE)
#define WRITE_AHEAD_BYTES   (PLAY_RATE / 50U * PLAY_FRAME_BYTES)    // 20 ms: the thread reads 10 ms at a time
#define PLAY_DELAY_100NS    800000U                                 // the audio processor holds 80 ms
#define RECORD_DELAY_100NS  200000U                                 // two blocks

#define HEADSET_RATE        8000U
#define HEADSET_CHANNELS    1U
#define HEADSET_BUFFER_SIZE 1280U                                   // 80 ms
#define HEADSET_BUFFER_STEP 320U
#define HEADSET_AHEAD_BYTES 320U                                    // 20 ms
#define HEADSET_DELAY_100NS 400000U                                 // on the air, about

// One of the four: its description, and what a stream needs from playback.c, recording.c or headset.c.
typedef struct {
    const PLAY_FORMAT   *Format;
    PPCFILTER_DESCRIPTOR Filter;
    bool  Capture;
    ULONG MinSize;                                                  // of the buffer
    ULONG SizeStep;
    void (*Attach)(void *Ring, ULONG Size);
    void (*Detach)(const void *Ring);
    void (*Rewind)(void);
    ULONG (*Position)(void);
    ULONG AheadBytes;
    ULONG Delay;
} SIDE;

static bool IsFormatOf(const SIDE *Side, PKSDATAFORMAT Format)
{
    const WAVEFORMATEX *Wave = &reinterpret_cast<PKSDATAFORMAT_WAVEFORMATEX>(Format)->WaveFormatEx;

    return Format->FormatSize >= sizeof(KSDATAFORMAT_WAVEFORMATEX) &&
           IsEqualGUIDAligned(Format->Specifier, KSDATAFORMAT_SPECIFIER_WAVEFORMATEX) &&
           IsEqualGUIDAligned(Format->SubFormat, KSDATAFORMAT_SUBTYPE_PCM) &&
           Wave->nChannels == Side->Format->Channels && Wave->nSamplesPerSec == Side->Format->Rate &&
           Wave->wBitsPerSample == SAMPLE_BITS;
}

/* --- the stream --- */

class CStream : public IMiniportWaveRTStream, public CUnknown
{
public:
    DECLARE_STD_UNKNOWN();
    explicit CStream(const SIDE *Side) : CUnknown(NULL), mSide(Side), mBuffer(NULL), mSize(0), mState(KSSTATE_STOP) {}
    ~CStream();
    IMP_IMiniportWaveRTStream;

private:
    void ReleaseBuffer();

    const SIDE *mSide;
    PVOID       mBuffer;
    ULONG       mSize;
    KSSTATE     mState;
};

CStream::~CStream()
{
    ReleaseBuffer();
}

void CStream::ReleaseBuffer()
{
    if (mBuffer != NULL) {
        mSide->Detach(mBuffer);
        ExFreePoolWithTag(mBuffer, MUNCH_AUDIO_TAG);
        mBuffer = NULL;
        mSize = 0;
    }
}

STDMETHODIMP CStream::NonDelegatingQueryInterface(REFIID Interface, PVOID *Object)
{
    if (!IsEqualGUIDAligned(Interface, IID_IUnknown) && !IsEqualGUIDAligned(Interface, IID_IMiniportWaveRTStream)) {
        *Object = NULL;
        return STATUS_INVALID_PARAMETER;
    }
    *Object = static_cast<PMINIPORTWAVERTSTREAM>(this);
    AddRef();
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS)
CStream::AllocateAudioBuffer(ULONG RequestedSize, PMDL *AudioBufferMdl, ULONG *ActualSize, ULONG *OffsetFromFirstPage,
                             MEMORY_CACHING_TYPE *CacheType)
{
    ULONG Size = max(min(RequestedSize, MAX_BUFFER_SIZE), mSide->MinSize);
    PVOID Buffer;
    PMDL  Mdl;

    if (mBuffer != NULL) {
        return STATUS_INVALID_DEVICE_STATE;
    }
    Size = (Size + mSide->SizeStep - 1U) / mSide->SizeStep * mSide->SizeStep;
    // Whole pages, all zero: Windows maps them into the program that plays or records.
    Buffer = ExAllocatePool2(POOL_FLAG_NON_PAGED, ROUND_TO_PAGES(Size), MUNCH_AUDIO_TAG);
    if (Buffer == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    Mdl = IoAllocateMdl(Buffer, Size, FALSE, FALSE, NULL);
    if (Mdl == NULL) {
        ExFreePoolWithTag(Buffer, MUNCH_AUDIO_TAG);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    MmBuildMdlForNonPagedPool(Mdl);
    mBuffer = Buffer;
    mSize = Size;
    *AudioBufferMdl = Mdl;
    *ActualSize = Size;
    *OffsetFromFirstPage = 0;
    *CacheType = MmCached;
    return STATUS_SUCCESS;
}

STDMETHODIMP_(VOID) CStream::FreeAudioBuffer(PMDL AudioBufferMdl, ULONG BufferSize)
{
    UNREFERENCED_PARAMETER(BufferSize);
    if (AudioBufferMdl != NULL) {
        IoFreeMdl(AudioBufferMdl);
    }
    ReleaseBuffer();
}

STDMETHODIMP_(VOID) CStream::GetHWLatency(PKSRTAUDIO_HWLATENCY Latency)
{
    Latency->FifoSize = 0;
    Latency->ChipsetDelay = 0;
    Latency->CodecDelay = mSide->Delay;
}

STDMETHODIMP_(NTSTATUS) CStream::GetPositionRegister(PKSRTAUDIO_HWREGISTER Register)
{
    UNREFERENCED_PARAMETER(Register);
    return STATUS_NOT_SUPPORTED;
}

STDMETHODIMP_(NTSTATUS) CStream::GetClockRegister(PKSRTAUDIO_HWREGISTER Register)
{
    UNREFERENCED_PARAMETER(Register);
    return STATUS_NOT_SUPPORTED;
}

STDMETHODIMP_(NTSTATUS) CStream::SetFormat(PKSDATAFORMAT DataFormat)
{
    return IsFormatOf(mSide, DataFormat) ? STATUS_SUCCESS : STATUS_NOT_SUPPORTED;
}

STDMETHODIMP_(NTSTATUS) CStream::SetState(KSSTATE State)
{
    if (State == KSSTATE_RUN && mState != KSSTATE_RUN) {
        if (mBuffer == NULL) {
            return STATUS_INVALID_DEVICE_STATE;
        }
        mSide->Attach(mBuffer, mSize);
    } else if (State != KSSTATE_RUN && mState == KSSTATE_RUN) {
        mSide->Detach(mBuffer);
    }
    if (State == KSSTATE_STOP) {
        mSide->Rewind();
    }
    mState = State;
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS) CStream::GetPosition(PKSAUDIO_POSITION Position)
{
    ULONG Offset = mSide->Position();

    Position->PlayOffset = Offset;
    Position->WriteOffset = mSize != 0 ? (Offset + mSide->AheadBytes) % mSize : 0;
    return STATUS_SUCCESS;
}

/* --- the filter --- */

#define SOUND_RANGE(Channels, Rate) \
    { { { sizeof(KSDATARANGE_AUDIO), 0, 0, 0, STATICGUIDOF(KSDATAFORMAT_TYPE_AUDIO), \
          STATICGUIDOF(KSDATAFORMAT_SUBTYPE_PCM), STATICGUIDOF(KSDATAFORMAT_SPECIFIER_WAVEFORMATEX) } }, \
      Channels, SAMPLE_BITS, SAMPLE_BITS, Rate, Rate }

static KSDATARANGE_AUDIO mSoundRange = SOUND_RANGE(PLAY_CHANNELS, PLAY_RATE);
static KSDATARANGE_AUDIO mHeadsetRange = SOUND_RANGE(HEADSET_CHANNELS, HEADSET_RATE);
static PKSDATARANGE mSoundRanges[] = { reinterpret_cast<PKSDATARANGE>(&mSoundRange) };
static PKSDATARANGE mHeadsetRanges[] = { reinterpret_cast<PKSDATARANGE>(&mHeadsetRange) };

static KSDATARANGE mBridgeRange = {
    { sizeof(KSDATARANGE), 0, 0, 0, STATICGUIDOF(KSDATAFORMAT_TYPE_AUDIO), STATICGUIDOF(KSDATAFORMAT_SUBTYPE_ANALOG),
      STATICGUIDOF(KSDATAFORMAT_SPECIFIER_NONE) }
};
static PKSDATARANGE mBridgeRanges[] = { &mBridgeRange };

// The stream, then WAVE_PIN_BRIDGE.
#define PINS(Ranges, Flow, BridgeFlow) { \
    { 1, 1, 0, NULL, \
      { 0, NULL, 0, NULL, ARRAYSIZE(Ranges), Ranges, Flow, KSPIN_COMMUNICATION_SINK, &KSCATEGORY_AUDIO, NULL, 0 } }, \
    { 0, 0, 0, NULL, \
      { 0, NULL, 0, NULL, ARRAYSIZE(mBridgeRanges), mBridgeRanges, BridgeFlow, KSPIN_COMMUNICATION_NONE, \
        &KSCATEGORY_AUDIO, NULL, 0 } } }

static PCPIN_DESCRIPTOR mPlayPins[] = PINS(mSoundRanges, KSPIN_DATAFLOW_IN, KSPIN_DATAFLOW_OUT);
static PCPIN_DESCRIPTOR mRecordPins[] = PINS(mSoundRanges, KSPIN_DATAFLOW_OUT, KSPIN_DATAFLOW_IN);
static PCPIN_DESCRIPTOR mHeadsetPlayPins[] = PINS(mHeadsetRanges, KSPIN_DATAFLOW_IN, KSPIN_DATAFLOW_OUT);
static PCPIN_DESCRIPTOR mHeadsetRecordPins[] = PINS(mHeadsetRanges, KSPIN_DATAFLOW_OUT, KSPIN_DATAFLOW_IN);

static PCNODE_DESCRIPTOR mPlayNodes[] = { { 0, NULL, &KSNODETYPE_DAC, NULL } };
static PCNODE_DESCRIPTOR mRecordNodes[] = { { 0, NULL, &KSNODETYPE_ADC, NULL } };

static PCCONNECTION_DESCRIPTOR mPlayConnections[] = {
    { PCFILTER_NODE, 0, 0, 1 },
    { 0, 0, PCFILTER_NODE, WAVE_PIN_BRIDGE }
};
static PCCONNECTION_DESCRIPTOR mRecordConnections[] = {
    { PCFILTER_NODE, WAVE_PIN_BRIDGE, 0, 1 },
    { 0, 0, PCFILTER_NODE, 0 }
};

#define FILTER(Pins, Nodes, Connections) \
    { 0, NULL, sizeof(PCPIN_DESCRIPTOR), ARRAYSIZE(Pins), Pins, sizeof(PCNODE_DESCRIPTOR), ARRAYSIZE(Nodes), Nodes, \
      ARRAYSIZE(Connections), Connections, 0, NULL }

static PCFILTER_DESCRIPTOR mPlayFilter = FILTER(mPlayPins, mPlayNodes, mPlayConnections);
static PCFILTER_DESCRIPTOR mRecordFilter = FILTER(mRecordPins, mRecordNodes, mRecordConnections);
static PCFILTER_DESCRIPTOR mHeadsetPlayFilter = FILTER(mHeadsetPlayPins, mPlayNodes, mPlayConnections);
static PCFILTER_DESCRIPTOR mHeadsetRecordFilter = FILTER(mHeadsetRecordPins, mRecordNodes, mRecordConnections);

// In the order of SOUND_END.
static const SIDE mSides[] = {
    { &RingBuiltInFormat, &mPlayFilter, false, MIN_BUFFER_SIZE, PAGE_SIZE,
      PlaybackAttach, PlaybackDetach, PlaybackRewind, PlaybackPosition, WRITE_AHEAD_BYTES, PLAY_DELAY_100NS },
    { &RingBuiltInFormat, &mRecordFilter, true, MIN_BUFFER_SIZE, PAGE_SIZE,
      RecordingAttach, RecordingDetach, RecordingRewind, RecordingPosition, 0, RECORD_DELAY_100NS },
    { &HeadsetFormat, &mHeadsetPlayFilter, false, HEADSET_BUFFER_SIZE, HEADSET_BUFFER_STEP,
      HeadsetPlayAttach, HeadsetPlayDetach, HeadsetPlayRewind, HeadsetPlayPosition, HEADSET_AHEAD_BYTES,
      HEADSET_DELAY_100NS },
    { &HeadsetFormat, &mHeadsetRecordFilter, true, HEADSET_BUFFER_SIZE, HEADSET_BUFFER_STEP,
      HeadsetRecordAttach, HeadsetRecordDetach, HeadsetRecordRewind, HeadsetRecordPosition, 0, HEADSET_DELAY_100NS }
};

class CWave : public IMiniportWaveRT, public CUnknown
{
public:
    DECLARE_STD_UNKNOWN();
    explicit CWave(const SIDE *Side) : CUnknown(NULL), mSide(Side) {}
    IMP_IMiniportWaveRT;

private:
    const SIDE *const mSide;
};

STDMETHODIMP CWave::NonDelegatingQueryInterface(REFIID Interface, PVOID *Object)
{
    if (!IsEqualGUIDAligned(Interface, IID_IUnknown) && !IsEqualGUIDAligned(Interface, IID_IMiniport) &&
        !IsEqualGUIDAligned(Interface, IID_IMiniportWaveRT)) {
        *Object = NULL;
        return STATUS_INVALID_PARAMETER;
    }
    *Object = static_cast<PMINIPORTWAVERT>(this);
    AddRef();
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS) CWave::GetDescription(PPCFILTER_DESCRIPTOR *Description)
{
    *Description = mSide->Filter;
    return STATUS_SUCCESS;
}

// There is only one format, so every matching question gets the same answer.
STDMETHODIMP_(NTSTATUS)
CWave::DataRangeIntersection(ULONG PinId, PKSDATARANGE DataRange, PKSDATARANGE MatchingDataRange,
                             ULONG OutputBufferLength, PVOID ResultantFormat, PULONG ResultantFormatLength)
{
    PKSDATAFORMAT_WAVEFORMATEX Format = static_cast<PKSDATAFORMAT_WAVEFORMATEX>(ResultantFormat);
    const ULONG                FrameBytes = PlayFrameBytes(mSide->Format);

    UNREFERENCED_PARAMETER(PinId);
    UNREFERENCED_PARAMETER(DataRange);
    UNREFERENCED_PARAMETER(MatchingDataRange);
    *ResultantFormatLength = sizeof(*Format);
    if (OutputBufferLength == 0) {
        return STATUS_BUFFER_OVERFLOW;
    }
    if (OutputBufferLength < sizeof(*Format)) {
        return STATUS_BUFFER_TOO_SMALL;
    }
    RtlZeroMemory(Format, sizeof(*Format));
    Format->DataFormat.FormatSize = sizeof(*Format);
    Format->DataFormat.SampleSize = FrameBytes;
    Format->DataFormat.MajorFormat = KSDATAFORMAT_TYPE_AUDIO;
    Format->DataFormat.SubFormat = KSDATAFORMAT_SUBTYPE_PCM;
    Format->DataFormat.Specifier = KSDATAFORMAT_SPECIFIER_WAVEFORMATEX;
    Format->WaveFormatEx.wFormatTag = WAVE_FORMAT_PCM;
    Format->WaveFormatEx.nChannels = static_cast<USHORT>(mSide->Format->Channels);
    Format->WaveFormatEx.nSamplesPerSec = mSide->Format->Rate;
    Format->WaveFormatEx.nAvgBytesPerSec = mSide->Format->Rate * FrameBytes;
    Format->WaveFormatEx.nBlockAlign = static_cast<USHORT>(FrameBytes);
    Format->WaveFormatEx.wBitsPerSample = SAMPLE_BITS;
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS) CWave::Init(PUNKNOWN UnknownAdapter, PRESOURCELIST ResourceList, PPORTWAVERT Port)
{
    UNREFERENCED_PARAMETER(UnknownAdapter);
    UNREFERENCED_PARAMETER(ResourceList);
    UNREFERENCED_PARAMETER(Port);
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS)
CWave::NewStream(PMINIPORTWAVERTSTREAM *Stream, PPORTWAVERTSTREAM PortStream, ULONG Pin, BOOLEAN Capture,
                 PKSDATAFORMAT DataFormat)
{
    CStream *New;

    UNREFERENCED_PARAMETER(PortStream);
    UNREFERENCED_PARAMETER(Pin);
    if ((Capture != FALSE) != mSide->Capture || !IsFormatOf(mSide, DataFormat)) {
        return STATUS_NOT_SUPPORTED;
    }
    New = new CStream(mSide);
    if (New == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    New->AddRef();
    *Stream = static_cast<PMINIPORTWAVERTSTREAM>(New);
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS) CWave::GetDeviceDescription(PDEVICE_DESCRIPTION DeviceDescription)
{
    RtlZeroMemory(DeviceDescription, sizeof(*DeviceDescription));
    DeviceDescription->Version = DEVICE_DESCRIPTION_VERSION;
    DeviceDescription->Dma32BitAddresses = TRUE;
    DeviceDescription->InterfaceType = Internal;
    DeviceDescription->MaximumLength = MAX_BUFFER_SIZE;
    return STATUS_SUCCESS;
}

PUNKNOWN NewWaveMiniport(SOUND_END End)
{
    CWave *Wave = new CWave(&mSides[End]);

    if (Wave == NULL) {
        return NULL;
    }
    Wave->AddRef();
    return static_cast<PMINIPORTWAVERT>(Wave);
}
