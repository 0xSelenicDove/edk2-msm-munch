/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * wave - the part of the sound device that exchanges sound with Windows: one filter for the speakers and
 * one for the microphone, each with one stream, 48 kHz, 16 bit, stereo.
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

// What a stream needs from playback.c or recording.c.
typedef struct {
    void (*Attach)(void *Ring, ULONG Size);
    void (*Detach)(const void *Ring);
    void (*Rewind)(void);
    ULONG (*Position)(void);
    ULONG AheadBytes;
    ULONG Delay;
} SIDE;

static const SIDE mPlay = {
    PlaybackAttach, PlaybackDetach, PlaybackRewind, PlaybackPosition, WRITE_AHEAD_BYTES, PLAY_DELAY_100NS
};
static const SIDE mRecord = {
    RecordingAttach, RecordingDetach, RecordingRewind, RecordingPosition, 0, RECORD_DELAY_100NS
};

static bool IsOurFormat(PKSDATAFORMAT Format)
{
    const WAVEFORMATEX *Wave = &reinterpret_cast<PKSDATAFORMAT_WAVEFORMATEX>(Format)->WaveFormatEx;

    return Format->FormatSize >= sizeof(KSDATAFORMAT_WAVEFORMATEX) &&
           IsEqualGUIDAligned(Format->Specifier, KSDATAFORMAT_SPECIFIER_WAVEFORMATEX) &&
           IsEqualGUIDAligned(Format->SubFormat, KSDATAFORMAT_SUBTYPE_PCM) && Wave->nChannels == PLAY_CHANNELS &&
           Wave->nSamplesPerSec == PLAY_RATE && Wave->wBitsPerSample == SAMPLE_BITS;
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
    ULONG Size = max(min(RequestedSize, MAX_BUFFER_SIZE), MIN_BUFFER_SIZE);
    PVOID Buffer;
    PMDL  Mdl;

    if (mBuffer != NULL) {
        return STATUS_INVALID_DEVICE_STATE;
    }
    // Whole pages: Windows maps them into the program that plays or records.
    Size = (Size + PAGE_SIZE - 1U) & ~(PAGE_SIZE - 1U);
    Buffer = ExAllocatePool2(POOL_FLAG_NON_PAGED, Size, MUNCH_AUDIO_TAG);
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
    return IsOurFormat(DataFormat) ? STATUS_SUCCESS : STATUS_NOT_SUPPORTED;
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

static KSDATARANGE_AUDIO mSoundRange = {
    { { sizeof(KSDATARANGE_AUDIO), 0, 0, 0, STATICGUIDOF(KSDATAFORMAT_TYPE_AUDIO),
        STATICGUIDOF(KSDATAFORMAT_SUBTYPE_PCM), STATICGUIDOF(KSDATAFORMAT_SPECIFIER_WAVEFORMATEX) } },
    PLAY_CHANNELS, SAMPLE_BITS, SAMPLE_BITS, PLAY_RATE, PLAY_RATE
};
static PKSDATARANGE mSoundRanges[] = { reinterpret_cast<PKSDATARANGE>(&mSoundRange) };

static KSDATARANGE mBridgeRange = {
    { sizeof(KSDATARANGE), 0, 0, 0, STATICGUIDOF(KSDATAFORMAT_TYPE_AUDIO), STATICGUIDOF(KSDATAFORMAT_SUBTYPE_ANALOG),
      STATICGUIDOF(KSDATAFORMAT_SPECIFIER_NONE) }
};
static PKSDATARANGE mBridgeRanges[] = { &mBridgeRange };

static PCPIN_DESCRIPTOR mPins[] = {
    { 1, 1, 0, NULL,
      { 0, NULL, 0, NULL, ARRAYSIZE(mSoundRanges), mSoundRanges, KSPIN_DATAFLOW_IN, KSPIN_COMMUNICATION_SINK,
        &KSCATEGORY_AUDIO, NULL, 0 } },
    { 0, 0, 0, NULL,                                        // WAVE_PIN_BRIDGE
      { 0, NULL, 0, NULL, ARRAYSIZE(mBridgeRanges), mBridgeRanges, KSPIN_DATAFLOW_OUT, KSPIN_COMMUNICATION_NONE,
        &KSCATEGORY_AUDIO, NULL, 0 } }
};

static PCNODE_DESCRIPTOR mNodes[] = { { 0, NULL, &KSNODETYPE_DAC, NULL } };

static PCCONNECTION_DESCRIPTOR mConnections[] = {
    { PCFILTER_NODE, 0, 0, 1 },
    { 0, 0, PCFILTER_NODE, WAVE_PIN_BRIDGE }
};

static PCFILTER_DESCRIPTOR mFilter = {
    0, NULL,
    sizeof(PCPIN_DESCRIPTOR), ARRAYSIZE(mPins), mPins,
    sizeof(PCNODE_DESCRIPTOR), ARRAYSIZE(mNodes), mNodes,
    ARRAYSIZE(mConnections), mConnections,
    0, NULL
};

static PCPIN_DESCRIPTOR mMicPins[] = {
    { 1, 1, 0, NULL,
      { 0, NULL, 0, NULL, ARRAYSIZE(mSoundRanges), mSoundRanges, KSPIN_DATAFLOW_OUT, KSPIN_COMMUNICATION_SINK,
        &KSCATEGORY_AUDIO, NULL, 0 } },
    { 0, 0, 0, NULL,                                        // WAVE_PIN_BRIDGE
      { 0, NULL, 0, NULL, ARRAYSIZE(mBridgeRanges), mBridgeRanges, KSPIN_DATAFLOW_IN, KSPIN_COMMUNICATION_NONE,
        &KSCATEGORY_AUDIO, NULL, 0 } }
};

static PCNODE_DESCRIPTOR mMicNodes[] = { { 0, NULL, &KSNODETYPE_ADC, NULL } };

static PCCONNECTION_DESCRIPTOR mMicConnections[] = {
    { PCFILTER_NODE, WAVE_PIN_BRIDGE, 0, 1 },
    { 0, 0, PCFILTER_NODE, 0 }
};

static PCFILTER_DESCRIPTOR mMicFilter = {
    0, NULL,
    sizeof(PCPIN_DESCRIPTOR), ARRAYSIZE(mMicPins), mMicPins,
    sizeof(PCNODE_DESCRIPTOR), ARRAYSIZE(mMicNodes), mMicNodes,
    ARRAYSIZE(mMicConnections), mMicConnections,
    0, NULL
};

class CWave : public IMiniportWaveRT, public CUnknown
{
public:
    DECLARE_STD_UNKNOWN();
    explicit CWave(bool Capture) : CUnknown(NULL), mCapture(Capture) {}
    IMP_IMiniportWaveRT;

private:
    const bool mCapture;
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
    *Description = mCapture ? &mMicFilter : &mFilter;
    return STATUS_SUCCESS;
}

// There is only one format, so every matching question gets the same answer.
STDMETHODIMP_(NTSTATUS)
CWave::DataRangeIntersection(ULONG PinId, PKSDATARANGE DataRange, PKSDATARANGE MatchingDataRange,
                             ULONG OutputBufferLength, PVOID ResultantFormat, PULONG ResultantFormatLength)
{
    PKSDATAFORMAT_WAVEFORMATEX Format = static_cast<PKSDATAFORMAT_WAVEFORMATEX>(ResultantFormat);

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
    Format->DataFormat.SampleSize = PLAY_FRAME_BYTES;
    Format->DataFormat.MajorFormat = KSDATAFORMAT_TYPE_AUDIO;
    Format->DataFormat.SubFormat = KSDATAFORMAT_SUBTYPE_PCM;
    Format->DataFormat.Specifier = KSDATAFORMAT_SPECIFIER_WAVEFORMATEX;
    Format->WaveFormatEx.wFormatTag = WAVE_FORMAT_PCM;
    Format->WaveFormatEx.nChannels = PLAY_CHANNELS;
    Format->WaveFormatEx.nSamplesPerSec = PLAY_RATE;
    Format->WaveFormatEx.nAvgBytesPerSec = PLAY_RATE * PLAY_FRAME_BYTES;
    Format->WaveFormatEx.nBlockAlign = PLAY_FRAME_BYTES;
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
    if ((Capture != FALSE) != mCapture || !IsOurFormat(DataFormat)) {
        return STATUS_NOT_SUPPORTED;
    }
    New = new CStream(mCapture ? &mRecord : &mPlay);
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

PUNKNOWN NewWaveMiniport(bool Capture)
{
    CWave *Wave = new CWave(Capture);

    if (Wave == NULL) {
        return NULL;
    }
    Wave->AddRef();
    return static_cast<PMINIPORTWAVERT>(Wave);
}
