/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * headsettopology - the plugs of the Bluetooth headset: Windows shows its speaker and microphone only while it is
 * connected, and changes their volume itself.
 *
 * The properties and events follow Microsoft's sysvad sample.
 */
#include "miniports.h"

#define EXTERNAL_PIN      0U
#define GET_ONLY          (KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_BASICSUPPORT)

static PPORTEVENTS volatile mEvents[2];         // speaker, microphone; NULL: not started

/* --- properties --- */

// Both answers are a list with one entry.  Returns the entry, or NULL if there is no room; Status is the answer then.
static PVOID OneEntry(PPCPROPERTY_REQUEST Request, ULONG EntrySize, NTSTATUS *Status)
{
    const ULONG      Size = sizeof(KSMULTIPLE_ITEM) + EntrySize;
    const ULONG      Room = Request->ValueSize;
    PKSMULTIPLE_ITEM Item = static_cast<PKSMULTIPLE_ITEM>(Request->Value);

    Request->ValueSize = Size;
    if (Room < Size) {
        *Status = Room == 0 ? STATUS_BUFFER_OVERFLOW : STATUS_BUFFER_TOO_SMALL;
        return NULL;
    }
    RtlZeroMemory(Item, Size);
    Item->Size = Size;
    Item->Count = 1;
    *Status = STATUS_SUCCESS;
    return Item + 1;
}

static NTSTATUS ReadJack(PPCPROPERTY_REQUEST Request)
{
    NTSTATUS            Status;
    PKSJACK_DESCRIPTION Jack = static_cast<PKSJACK_DESCRIPTION>(OneEntry(Request, sizeof(*Jack), &Status));

    if (Jack != NULL) {
        Jack->ChannelMapping = KSAUDIO_SPEAKER_MONO;
        Jack->ConnectionType = eConnTypeOtherDigital;
        Jack->GeoLocation = eGeoLocNotApplicable;
        Jack->GenLocation = eGenLocOther;
        Jack->PortConnection = ePortConnUnknown;
        Jack->IsConnected = HeadsetIsConnected() ? TRUE : FALSE;
    }
    return Status;
}

// Says that IsConnected can be believed.
static NTSTATUS ReadJackAbilities(PPCPROPERTY_REQUEST Request)
{
    NTSTATUS             Status;
    PKSJACK_DESCRIPTION2 Jack = static_cast<PKSJACK_DESCRIPTION2>(OneEntry(Request, sizeof(*Jack), &Status));

    if (Jack != NULL) {
        Jack->JackCapabilities = JACKDESC2_PRESENCE_DETECT_CAPABILITY;
    }
    return Status;
}

static NTSTATUS JackProperty(PPCPROPERTY_REQUEST Request)
{
    if (Request->Verb & KSPROPERTY_TYPE_BASICSUPPORT) {
        if (Request->ValueSize < sizeof(ULONG)) {
            return STATUS_BUFFER_TOO_SMALL;
        }
        *static_cast<PULONG>(Request->Value) = GET_ONLY;
        Request->ValueSize = sizeof(ULONG);
        return STATUS_SUCCESS;
    }
    if (Request->InstanceSize < sizeof(ULONG) || *static_cast<PULONG>(Request->Instance) != EXTERNAL_PIN) {
        return STATUS_INVALID_PARAMETER;
    }
    return Request->PropertyItem->Id == KSPROPERTY_JACK_DESCRIPTION ? ReadJack(Request) : ReadJackAbilities(Request);
}

/* --- events --- */

static NTSTATUS JackEvent(PPCEVENT_REQUEST Request, ULONG Side)
{
    if (Request->Verb == PCEVENT_VERB_ADD) {
        if (Request->EventEntry == NULL || mEvents[Side] == NULL) {
            return STATUS_UNSUCCESSFUL;
        }
        mEvents[Side]->AddEventToEventList(Request->EventEntry);
    }
    return STATUS_SUCCESS;                      // PortCls removes entries itself
}

static NTSTATUS SpeakerJackEvent(PPCEVENT_REQUEST Request)
{
    return JackEvent(Request, 0);
}

static NTSTATUS MicJackEvent(PPCEVENT_REQUEST Request)
{
    return JackEvent(Request, 1);
}

extern "C" void HeadsetJackChanged(void)
{
    for (ULONG Side = 0; Side < ARRAYSIZE(mEvents); Side++) {
        PPORTEVENTS Events = mEvents[Side];

        if (Events != NULL) {
            Events->GenerateEventList(const_cast<GUID *>(&KSEVENTSETID_PinCapsChange), KSEVENT_PINCAPS_JACKINFOCHANGE,
                                      TRUE, EXTERNAL_PIN, FALSE, 0);
        }
    }
}

/* --- the filters --- */

static PCPROPERTY_ITEM mJackItems[] = {
    { &KSPROPSETID_Jack, KSPROPERTY_JACK_DESCRIPTION, GET_ONLY, JackProperty },
    { &KSPROPSETID_Jack, KSPROPERTY_JACK_DESCRIPTION2, GET_ONLY, JackProperty }
};
static PCEVENT_ITEM mSpeakerEvent = {
    &KSEVENTSETID_PinCapsChange, KSEVENT_PINCAPS_JACKINFOCHANGE, KSEVENT_TYPE_ENABLE | KSEVENT_TYPE_BASICSUPPORT,
    SpeakerJackEvent
};
static PCEVENT_ITEM mMicEvent = {
    &KSEVENTSETID_PinCapsChange, KSEVENT_PINCAPS_JACKINFOCHANGE, KSEVENT_TYPE_ENABLE | KSEVENT_TYPE_BASICSUPPORT,
    MicJackEvent
};
static PCAUTOMATION_TABLE mSpeakerTable = {
    sizeof(PCPROPERTY_ITEM), ARRAYSIZE(mJackItems), mJackItems, 0, 0, NULL, sizeof(PCEVENT_ITEM), 1, &mSpeakerEvent
};
static PCAUTOMATION_TABLE mMicTable = {
    sizeof(PCPROPERTY_ITEM), ARRAYSIZE(mJackItems), mJackItems, 0, 0, NULL, sizeof(PCEVENT_ITEM), 1, &mMicEvent
};

static KSDATARANGE mBridgeRange = {
    { sizeof(KSDATARANGE), 0, 0, 0, STATICGUIDOF(KSDATAFORMAT_TYPE_AUDIO), STATICGUIDOF(KSDATAFORMAT_SUBTYPE_ANALOG),
      STATICGUIDOF(KSDATAFORMAT_SPECIFIER_NONE) }
};
static PKSDATARANGE mBridgeRanges[] = { &mBridgeRange };

#define BRIDGE(Flow, Category) \
    { 0, 0, 0, NULL, \
      { 0, NULL, 0, NULL, ARRAYSIZE(mBridgeRanges), mBridgeRanges, Flow, KSPIN_COMMUNICATION_NONE, Category, NULL, 0 } }

// EXTERNAL_PIN, HEADSET_PIN_WAVE
static PCPIN_DESCRIPTOR mSpeakerPins[] = {
    BRIDGE(KSPIN_DATAFLOW_OUT, &KSNODETYPE_HEADSET_SPEAKERS), BRIDGE(KSPIN_DATAFLOW_IN, &KSCATEGORY_AUDIO)
};
static PCPIN_DESCRIPTOR mMicPins[] = {
    BRIDGE(KSPIN_DATAFLOW_IN, &KSNODETYPE_HEADSET_MICROPHONE), BRIDGE(KSPIN_DATAFLOW_OUT, &KSCATEGORY_AUDIO)
};
static PCCONNECTION_DESCRIPTOR mSpeakerConnection = { PCFILTER_NODE, HEADSET_PIN_WAVE, PCFILTER_NODE, EXTERNAL_PIN };
static PCCONNECTION_DESCRIPTOR mMicConnection = { PCFILTER_NODE, EXTERNAL_PIN, PCFILTER_NODE, HEADSET_PIN_WAVE };

static PCFILTER_DESCRIPTOR mFilters[] = {
    { 0, &mSpeakerTable, sizeof(PCPIN_DESCRIPTOR), ARRAYSIZE(mSpeakerPins), mSpeakerPins, sizeof(PCNODE_DESCRIPTOR), 0,
      NULL, 1, &mSpeakerConnection, 0, NULL },
    { 0, &mMicTable, sizeof(PCPIN_DESCRIPTOR), ARRAYSIZE(mMicPins), mMicPins, sizeof(PCNODE_DESCRIPTOR), 0, NULL, 1,
      &mMicConnection, 0, NULL }
};

/* --- the miniport --- */

class CHeadsetTopology : public IMiniportTopology, public CUnknown
{
public:
    DECLARE_STD_UNKNOWN();
    explicit CHeadsetTopology(bool Capture) : CUnknown(NULL), mSide(Capture ? 1U : 0U), mOwnEvents(NULL) {}
    ~CHeadsetTopology();
    IMP_IMiniportTopology;

private:
    const ULONG mSide;
    PPORTEVENTS mOwnEvents;
};

CHeadsetTopology::~CHeadsetTopology()
{
    if (mOwnEvents != NULL) {
        mEvents[mSide] = NULL;                  // the headset's thread has ended before this
        mOwnEvents->Release();
    }
}

STDMETHODIMP CHeadsetTopology::NonDelegatingQueryInterface(REFIID Interface, PVOID *Object)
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

STDMETHODIMP_(NTSTATUS) CHeadsetTopology::GetDescription(PPCFILTER_DESCRIPTOR *Description)
{
    *Description = &mFilters[mSide];
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS)
CHeadsetTopology::DataRangeIntersection(ULONG PinId, PKSDATARANGE DataRange, PKSDATARANGE MatchingDataRange,
                                        ULONG OutputBufferLength, PVOID ResultantFormat, PULONG ResultantFormatLength)
{
    UNREFERENCED_PARAMETER(PinId);
    UNREFERENCED_PARAMETER(DataRange);
    UNREFERENCED_PARAMETER(MatchingDataRange);
    UNREFERENCED_PARAMETER(OutputBufferLength);
    UNREFERENCED_PARAMETER(ResultantFormat);
    *ResultantFormatLength = 0;
    return STATUS_NOT_IMPLEMENTED;              // PortCls answers for bridge pins
}

STDMETHODIMP_(NTSTATUS) CHeadsetTopology::Init(PUNKNOWN UnknownAdapter, PRESOURCELIST ResourceList, PPORTTOPOLOGY Port)
{
    NTSTATUS Status = Port->QueryInterface(IID_IPortEvents, reinterpret_cast<PVOID *>(&mOwnEvents));

    UNREFERENCED_PARAMETER(UnknownAdapter);
    UNREFERENCED_PARAMETER(ResourceList);
    if (!NT_SUCCESS(Status)) {
        mOwnEvents = NULL;
        return Status;
    }
    mEvents[mSide] = mOwnEvents;
    return STATUS_SUCCESS;
}

PUNKNOWN NewHeadsetTopologyMiniport(bool Capture)
{
    CHeadsetTopology *Topology = new CHeadsetTopology(Capture);

    if (Topology == NULL) {
        return NULL;
    }
    Topology->AddRef();
    return static_cast<PMINIPORTTOPOLOGY>(Topology);
}
