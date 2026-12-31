/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * topology - the part of the sound device behind the stream: volume, mute and the built-in speakers; and the
 * built-in microphone, whose volume Windows changes itself.
 *
 * Adapted from lgs3137's elish-audio and nishant713's pipa-audio (BSD-2-Clause-Patent).
 */
#include "miniports.h"

#define PIN_SPEAKERS      1U
#define PIN_MICROPHONE    0U
#define ALL_CHANNELS      0xFFFFFFFFU
#define VOLUME_STEP       (PLAY_DB / 2)
#define GET_AND_SET       (KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_SET | KSPROPERTY_TYPE_BASICSUPPORT)

typedef struct {
    KSPROPERTY_DESCRIPTION   Description;
    KSPROPERTY_MEMBERSHEADER Members;
    KSPROPERTY_STEPPING_LONG Range[PLAY_CHANNELS];
} VOLUME_DESCRIPTION;

// True if Value has room for Size bytes.  If not, Status is the answer.
static bool HasRoom(PPCPROPERTY_REQUEST Request, ULONG Size, NTSTATUS *Status)
{
    bool Enough = Request->ValueSize >= Size;

    *Status = Enough ? STATUS_SUCCESS : Request->ValueSize == 0 ? STATUS_BUFFER_OVERFLOW : STATUS_BUFFER_TOO_SMALL;
    Request->ValueSize = Size;
    return Enough;
}

static void FillDescription(PKSPROPERTY_DESCRIPTION Description, ULONG Size, ULONG Type, ULONG Members)
{
    RtlZeroMemory(Description, sizeof(*Description));
    Description->AccessFlags = GET_AND_SET;
    Description->DescriptionSize = Size;
    Description->PropTypeSet.Set = KSPROPTYPESETID_General;
    Description->PropTypeSet.Id = Type;
    Description->MembersListCount = Members;
}

// Windows first asks for the flags only, then for the size, then for everything.
static NTSTATUS Describe(PPCPROPERTY_REQUEST Request, ULONG FullSize, ULONG Type, ULONG Members)
{
    NTSTATUS Status;

    if (Request->ValueSize >= sizeof(KSPROPERTY_DESCRIPTION)) {
        FillDescription(static_cast<PKSPROPERTY_DESCRIPTION>(Request->Value), FullSize, Type, Members);
        Request->ValueSize = sizeof(KSPROPERTY_DESCRIPTION);
        return STATUS_SUCCESS;
    }
    if (Request->ValueSize >= sizeof(ULONG)) {
        *static_cast<PULONG>(Request->Value) = GET_AND_SET;
        Request->ValueSize = sizeof(ULONG);
        return STATUS_SUCCESS;
    }
    (void)HasRoom(Request, FullSize, &Status);
    return Status;
}

static NTSTATUS DescribeVolume(PPCPROPERTY_REQUEST Request)
{
    VOLUME_DESCRIPTION *Volume = static_cast<VOLUME_DESCRIPTION *>(Request->Value);
    ULONG               I;

    if (Request->ValueSize < sizeof(*Volume)) {
        return Describe(Request, sizeof(*Volume), VT_I4, 1);
    }
    RtlZeroMemory(Volume, sizeof(*Volume));
    FillDescription(&Volume->Description, sizeof(*Volume), VT_I4, 1);
    Volume->Members.MembersFlags = KSPROPERTY_MEMBER_STEPPEDRANGES;
    Volume->Members.MembersSize = sizeof(KSPROPERTY_STEPPING_LONG);
    Volume->Members.MembersCount = PLAY_CHANNELS;
    Volume->Members.Flags = KSPROPERTY_MEMBER_FLAG_BASICSUPPORT_MULTICHANNEL;
    for (I = 0; I < PLAY_CHANNELS; I++) {
        Volume->Range[I].SteppingDelta = VOLUME_STEP;
        Volume->Range[I].Bounds.SignedMinimum = PLAY_LOWEST_DB;
        Volume->Range[I].Bounds.SignedMaximum = 0;
    }
    Request->ValueSize = sizeof(*Volume);
    return STATUS_SUCCESS;
}

static NTSTATUS VolumeProperty(PPCPROPERTY_REQUEST Request)
{
    NTSTATUS Status;
    PLONG    Value = static_cast<PLONG>(Request->Value);
    ULONG    Channel;
    ULONG    I;

    if (Request->Verb & KSPROPERTY_TYPE_BASICSUPPORT) {
        return DescribeVolume(Request);
    }
    if (Request->InstanceSize < sizeof(Channel)) {
        return STATUS_INVALID_PARAMETER;
    }
    Channel = *static_cast<PULONG>(Request->Instance);
    if (Channel >= PLAY_CHANNELS && Channel != ALL_CHANNELS) {
        return STATUS_INVALID_PARAMETER;
    }
    if (!HasRoom(Request, sizeof(*Value), &Status)) {
        return Status;
    }
    if (Request->Verb & KSPROPERTY_TYPE_GET) {
        *Value = PlaybackVolume(Channel == ALL_CHANNELS ? 0 : Channel);
        return STATUS_SUCCESS;
    }
    for (I = 0; I < PLAY_CHANNELS; I++) {
        if (Channel == I || Channel == ALL_CHANNELS) {
            PlaybackSetVolume(I, *Value);
        }
    }
    return STATUS_SUCCESS;
}

static NTSTATUS MuteProperty(PPCPROPERTY_REQUEST Request)
{
    NTSTATUS Status;
    PBOOL    Value = static_cast<PBOOL>(Request->Value);

    if (Request->Verb & KSPROPERTY_TYPE_BASICSUPPORT) {
        return Describe(Request, sizeof(KSPROPERTY_DESCRIPTION), VT_BOOL, 0);
    }
    if (!HasRoom(Request, sizeof(*Value), &Status)) {
        return Status;
    }
    if (Request->Verb & KSPROPERTY_TYPE_GET) {
        *Value = PlaybackIsMuted() ? TRUE : FALSE;
    } else {
        PlaybackMute(*Value != FALSE);
    }
    return STATUS_SUCCESS;
}

static NTSTATUS DescribeJack(PPCPROPERTY_REQUEST Request, ULONG Pin, ULONG Channels)
{
    PKSMULTIPLE_ITEM    Item = static_cast<PKSMULTIPLE_ITEM>(Request->Value);
    PKSJACK_DESCRIPTION Jack;
    const ULONG         Size = sizeof(KSMULTIPLE_ITEM) + sizeof(KSJACK_DESCRIPTION);
    NTSTATUS            Status;

    if (Request->InstanceSize < sizeof(ULONG) || *static_cast<PULONG>(Request->Instance) != Pin) {
        return STATUS_INVALID_PARAMETER;
    }
    if (!HasRoom(Request, Size, &Status)) {
        return Status;
    }
    Item->Size = Size;
    Item->Count = 1;
    Jack = reinterpret_cast<PKSJACK_DESCRIPTION>(Item + 1);
    RtlZeroMemory(Jack, sizeof(*Jack));
    Jack->ChannelMapping = Channels;
    Jack->ConnectionType = eConnTypeUnknown;
    Jack->GeoLocation = eGeoLocFront;
    Jack->GenLocation = eGenLocPrimaryBox;
    Jack->PortConnection = ePortConnIntegratedDevice;
    Jack->IsConnected = TRUE;
    return STATUS_SUCCESS;
}

static NTSTATUS JackProperty(PPCPROPERTY_REQUEST Request)
{
    return DescribeJack(Request, PIN_SPEAKERS, KSAUDIO_SPEAKER_STEREO);
}

static NTSTATUS MicJackProperty(PPCPROPERTY_REQUEST Request)
{
    return DescribeJack(Request, PIN_MICROPHONE, 0);
}

static PCPROPERTY_ITEM mVolumeItem = { &KSPROPSETID_Audio, KSPROPERTY_AUDIO_VOLUMELEVEL, GET_AND_SET, VolumeProperty };
static PCPROPERTY_ITEM mMuteItem = { &KSPROPSETID_Audio, KSPROPERTY_AUDIO_MUTE, GET_AND_SET, MuteProperty };
static PCPROPERTY_ITEM mJackItem = {
    &KSPROPSETID_Jack, KSPROPERTY_JACK_DESCRIPTION, KSPROPERTY_TYPE_GET, JackProperty
};
static PCPROPERTY_ITEM mMicJackItem = {
    &KSPROPSETID_Jack, KSPROPERTY_JACK_DESCRIPTION, KSPROPERTY_TYPE_GET, MicJackProperty
};

static PCAUTOMATION_TABLE mVolumeTable = { sizeof(PCPROPERTY_ITEM), 1, &mVolumeItem, 0, 0, NULL, 0, 0, NULL };
static PCAUTOMATION_TABLE mMuteTable = { sizeof(PCPROPERTY_ITEM), 1, &mMuteItem, 0, 0, NULL, 0, 0, NULL };
static PCAUTOMATION_TABLE mFilterTable = { sizeof(PCPROPERTY_ITEM), 1, &mJackItem, 0, 0, NULL, 0, 0, NULL };
static PCAUTOMATION_TABLE mMicFilterTable = { sizeof(PCPROPERTY_ITEM), 1, &mMicJackItem, 0, 0, NULL, 0, 0, NULL };

static KSDATARANGE mBridgeRange = {
    { sizeof(KSDATARANGE), 0, 0, 0, STATICGUIDOF(KSDATAFORMAT_TYPE_AUDIO), STATICGUIDOF(KSDATAFORMAT_SUBTYPE_ANALOG),
      STATICGUIDOF(KSDATAFORMAT_SPECIFIER_NONE) }
};
static PKSDATARANGE mBridgeRanges[] = { &mBridgeRange };

static PCPIN_DESCRIPTOR mPins[] = {
    { 0, 0, 0, NULL,                                        // TOPOLOGY_PIN_WAVE
      { 0, NULL, 0, NULL, ARRAYSIZE(mBridgeRanges), mBridgeRanges, KSPIN_DATAFLOW_IN, KSPIN_COMMUNICATION_NONE,
        &KSCATEGORY_AUDIO, NULL, 0 } },
    { 0, 0, 0, NULL,                                        // PIN_SPEAKERS
      { 0, NULL, 0, NULL, ARRAYSIZE(mBridgeRanges), mBridgeRanges, KSPIN_DATAFLOW_OUT, KSPIN_COMMUNICATION_NONE,
        &KSNODETYPE_SPEAKER, NULL, 0 } }
};

static PCNODE_DESCRIPTOR mNodes[] = {
    { 0, &mVolumeTable, &KSNODETYPE_VOLUME, &KSAUDFNAME_MASTER_VOLUME },
    { 0, &mMuteTable, &KSNODETYPE_MUTE, &KSAUDFNAME_MASTER_MUTE }
};

static PCCONNECTION_DESCRIPTOR mConnections[] = {
    { PCFILTER_NODE, TOPOLOGY_PIN_WAVE, 0, 1 },
    { 0, 0, 1, 1 },
    { 1, 0, PCFILTER_NODE, PIN_SPEAKERS }
};

static PCFILTER_DESCRIPTOR mFilter = {
    0, &mFilterTable,
    sizeof(PCPIN_DESCRIPTOR), ARRAYSIZE(mPins), mPins,
    sizeof(PCNODE_DESCRIPTOR), ARRAYSIZE(mNodes), mNodes,
    ARRAYSIZE(mConnections), mConnections,
    0, NULL
};

static PCPIN_DESCRIPTOR mMicPins[] = {
    { 0, 0, 0, NULL,                                        // PIN_MICROPHONE
      { 0, NULL, 0, NULL, ARRAYSIZE(mBridgeRanges), mBridgeRanges, KSPIN_DATAFLOW_IN, KSPIN_COMMUNICATION_NONE,
        &KSNODETYPE_MICROPHONE, NULL, 0 } },
    { 0, 0, 0, NULL,                                        // MIC_TOPOLOGY_PIN_WAVE
      { 0, NULL, 0, NULL, ARRAYSIZE(mBridgeRanges), mBridgeRanges, KSPIN_DATAFLOW_OUT, KSPIN_COMMUNICATION_NONE,
        &KSCATEGORY_AUDIO, NULL, 0 } }
};

static PCCONNECTION_DESCRIPTOR mMicConnections[] = {
    { PCFILTER_NODE, PIN_MICROPHONE, PCFILTER_NODE, MIC_TOPOLOGY_PIN_WAVE }
};

static PCFILTER_DESCRIPTOR mMicFilter = {
    0, &mMicFilterTable,
    sizeof(PCPIN_DESCRIPTOR), ARRAYSIZE(mMicPins), mMicPins,
    sizeof(PCNODE_DESCRIPTOR), 0, NULL,
    ARRAYSIZE(mMicConnections), mMicConnections,
    0, NULL
};

class CTopology : public IMiniportTopology, public CUnknown
{
public:
    DECLARE_STD_UNKNOWN();
    explicit CTopology(bool Capture) : CUnknown(NULL), mCapture(Capture) {}
    IMP_IMiniportTopology;

private:
    const bool mCapture;
};

STDMETHODIMP CTopology::NonDelegatingQueryInterface(REFIID Interface, PVOID *Object)
{
    if (!IsEqualGUIDAligned(Interface, IID_IUnknown) && !IsEqualGUIDAligned(Interface, IID_IMiniport) &&
        !IsEqualGUIDAligned(Interface, IID_IMiniportTopology)) {
        *Object = NULL;
        return STATUS_INVALID_PARAMETER;
    }
    *Object = static_cast<PMINIPORTTOPOLOGY>(this);
    AddRef();
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS) CTopology::GetDescription(PPCFILTER_DESCRIPTOR *Description)
{
    *Description = mCapture ? &mMicFilter : &mFilter;
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS)
CTopology::DataRangeIntersection(ULONG PinId, PKSDATARANGE DataRange, PKSDATARANGE MatchingDataRange,
                                 ULONG OutputBufferLength, PVOID ResultantFormat, PULONG ResultantFormatLength)
{
    UNREFERENCED_PARAMETER(PinId);
    UNREFERENCED_PARAMETER(DataRange);
    UNREFERENCED_PARAMETER(MatchingDataRange);
    UNREFERENCED_PARAMETER(OutputBufferLength);
    UNREFERENCED_PARAMETER(ResultantFormat);
    *ResultantFormatLength = 0;
    return STATUS_NOT_IMPLEMENTED;                          // PortCls answers for bridge pins
}

STDMETHODIMP_(NTSTATUS) CTopology::Init(PUNKNOWN UnknownAdapter, PRESOURCELIST ResourceList, PPORTTOPOLOGY Port)
{
    UNREFERENCED_PARAMETER(UnknownAdapter);
    UNREFERENCED_PARAMETER(ResourceList);
    UNREFERENCED_PARAMETER(Port);
    return STATUS_SUCCESS;
}

PUNKNOWN NewTopologyMiniport(bool Capture)
{
    CTopology *Topology = new CTopology(Capture);

    if (Topology == NULL) {
        return NULL;
    }
    Topology->AddRef();
    return static_cast<PMINIPORTTOPOLOGY>(Topology);
}
