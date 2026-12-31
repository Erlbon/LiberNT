/*
 * PROJECT:     LiberNT Intel Wireless 7000 Series Native 802.11 Miniport
 * LICENSE:     GPL-3.0-or-later AND BSD-3-Clause (the parts from Linux iwlwifi, see COPYING.iwlwifi)
 * PURPOSE:     Connect logic (MLME): open-system authentication, association, session protection and the
 *              NDIS indications nwifi expects. The time event commands are from the Linux mvm/time-event.c.
 * COPYRIGHT:   Copyright 2026 Erlbon
 *              Parts copyright Intel, see COPYING.iwlwifi
 */

#include "iwl7000.h"

#define IWL_TIME_EVENT_CMD              0x29
#define IWL_TE_CMD_SIZE                 36      /* struct iwl_time_event_cmd, MAC_TIME_EVENT_CMD_API_S_VER_2 */
#define IWL_TE_ACTION_ADD               1
#define IWL_TE_ACTION_REMOVE            3
#define IWL_TE_BSS_STA_AGGRESSIVE_ASSOC 0
#define IWL_TE_NOTIF_HOST_EVENT_START   0x0001
#define IWL_TE_NOTIF_HOST_EVENT_END     0x0002
#define IWL_TE_START_IMMEDIATELY        0x0800
#define IWL_TE_DURATION_TU              600     /* IWL_MVM_TE_SESSION_PROTECTION_MAX_TIME_MS */
#define IWL_TE_MIN_TU                   400     /* IWL_MVM_TE_SESSION_PROTECTION_MIN_TIME_MS */
#define IWL_TE_MAX_DELAY_TU             500
#define IWL_TE_RESP_UNIQUE_ID           8       /* struct iwl_time_event_resp: status, id, unique_id, id_and_color */
#define IWL_TE_NOTIF_SIZE               24      /* struct iwl_time_event_notif */
#define IWL_TU_100NS                    10240   /* one TU, 1024 microseconds, in units of 100 ns */

#define IWL_CAP_ESS                     0x0001
#define IWL_CAP_IBSS                    0x0002
#define IWL_CAP_PRIVACY                 0x0010
#define IWL_CAP_SHORT_PREAMBLE          0x0020
#define IWL_CAP_SHORT_SLOT_TIME         0x0400
#define IWL_LISTEN_INTERVAL             1       /* beacons: always acceptable to the AP */
#define IWL_EID_SSID                    0
#define IWL_EID_SUPPORTED_RATES         1
#define IWL_EID_TIM                     5
#define IWL_EID_RSN                     48
#define IWL_EID_EXT_SUPPORTED_RATES     50
#define IWL_RSN_MFPR                    0x0040  /* management frame protection required: not supported */
#define IWL_MAX_RATES_ELEMENT           255
#define IWL_ASSOC_REQ_MAX               640
#define IWL_REASON_LEAVING              3       /* deauthenticated because the sending STA is leaving */

/* The suites a 7265 does in firmware (decision 3: WPA2-PSK with CCMP only) */
static const UCHAR IwlRsnOurs[] =
{
    IWL_EID_RSN, 20,
    1, 0,                       /* version */
    0x00, 0x0F, 0xAC, 4,        /* group cipher CCMP */
    1, 0, 0x00, 0x0F, 0xAC, 4,  /* one pairwise cipher: CCMP */
    1, 0, 0x00, 0x0F, 0xAC, 2,  /* one AKM: PSK */
    0, 0                        /* capabilities */
};

/*
 * iwl_mvm_protect_session's command: ADD a TE_BSS_STA_AGGRESSIVE_ASSOC event now, 600 TU long, one
 * repetition, with host notifications at its start and end; REMOVE names the event by the unique id
 * the ADD response gave. Returns the command size.
 */
ULONG
IwlBuildTimeEventCmd(PUCHAR Cmd, ULONG Action, ULONG Id)
{
    RtlZeroMemory(Cmd, IWL_TE_CMD_SIZE);
    IwlPut32(Cmd + 4, Action);
    IwlPut32(Cmd + 8, Id);
    if (Action == IWL_TE_ACTION_ADD)
    {
        IwlPut32(Cmd + 16, IWL_TE_MAX_DELAY_TU);
        IwlPut32(Cmd + 24, 1);
        IwlPut32(Cmd + 28, IWL_TE_DURATION_TU);
        Cmd[32] = 1;
        IwlPut16(Cmd + 34, IWL_TE_NOTIF_HOST_EVENT_START | IWL_TE_NOTIF_HOST_EVENT_END | IWL_TE_START_IMMEDIATELY);
    }
    return IWL_TE_CMD_SIZE;
}

/*
 * iwl_mvm_te_handle_notif, reduced: the firmware says which event started (and did run, status
 * not 0) or ended. The connect code compares the unique ids with the one it was given.
 */
VOID
IwlMlmeHandleTimeEvent(IWL_DEVICE *Dev, const UCHAR *Packet, ULONG Length)
{
    const UCHAR *Notif = Packet + 8;
    ULONG Uid, Action, Status;

    if (Length < 8 + IWL_TE_NOTIF_SIZE)
        return;

    Uid = IwlGet32(Notif + 8);
    Action = IwlGet32(Notif + 16);
    Status = IwlGet32(Notif + 20);
    if (Action & IWL_TE_NOTIF_HOST_EVENT_START)
    {
        if (Status)
        {
            Dev->TeStartTime = KeQueryInterruptTime();
            Dev->TeStartUid = Uid;
        }
        else
            DPRINT1("IWL7000: time event 0x%lx was not executed\n", Uid);
    }
    if (Action & IWL_TE_NOTIF_HOST_EVENT_END)
        Dev->TeEndUid = Uid;
}

/* The event the connect code added has started, has not ended, and has at least MinTu left */
BOOLEAN
IwlSessionProtected(const IWL_DEVICE *Dev, ULONG MinTu)
{
    ULONG Uid = Dev->TeUid;

    if (!Uid || Dev->TeStartUid != Uid || Dev->TeEndUid == Uid)
        return FALSE;
    return KeQueryInterruptTime() + (ULONGLONG)MinTu * IWL_TU_100NS <
           Dev->TeStartTime + (ULONGLONG)IWL_TE_DURATION_TU * IWL_TU_100NS;
}

/* Information elements: the first element with the given id, or NULL; an element that overruns the buffer ends the walk */
static
const UCHAR *
IwlFindIe(const UCHAR *Ies, ULONG Length, UCHAR Id)
{
    const UCHAR *End = Ies + Length;

    for (; Ies + 2 <= End && Ies + 2 + Ies[1] <= End; Ies += 2 + Ies[1])
    {
        if (Ies[0] == Id)
            return Ies;
    }
    return NULL;
}

static
BOOLEAN
IwlIsSuite(const UCHAR *Suite, UCHAR Type)
{
    return Suite[0] == 0x00 && Suite[1] == 0x0F && Suite[2] == 0xAC && Suite[3] == Type;
}

/* The AP's RSN element (with its 2-byte header) offers what we do: CCMP as group and pairwise cipher, PSK, and does not demand PMF */
static
BOOLEAN
IwlRsnAcceptable(const UCHAR *Rsn)
{
    const UCHAR *P = Rsn + 2;
    const UCHAR *End = P + Rsn[1];
    BOOLEAN Found = FALSE;
    ULONG Count, i;

    if (End - P < 2 + 4 + 2 || IwlGet16(P) != 1 || !IwlIsSuite(P + 2, 4))
        return FALSE;
    P += 6;
    Count = IwlGet16(P);
    P += 2;
    if ((ULONG)(End - P) < Count * 4 + 2)
        return FALSE;
    for (i = 0; i < Count; i++)
        Found |= IwlIsSuite(P + i * 4, 4);
    if (!Found)
        return FALSE;
    P += Count * 4;

    Count = IwlGet16(P);
    P += 2;
    if ((ULONG)(End - P) < Count * 4)
        return FALSE;
    Found = FALSE;
    for (i = 0; i < Count; i++)
        Found |= IwlIsSuite(P + i * 4, 2);
    if (!Found)
        return FALSE;
    P += Count * 4;

    return End - P < 2 || !(IwlGet16(P) & IWL_RSN_MFPR);
}

/* An infrastructure BSS with supported rates that we can join with the wanted security: open means no privacy bit, secure means WPA2-PSK with CCMP */
BOOLEAN
IwlBssUsable(const IWL_BSS *Bss, BOOLEAN Secure)
{
    const UCHAR *Rsn;

    if ((Bss->Capability & (IWL_CAP_ESS | IWL_CAP_IBSS)) != IWL_CAP_ESS ||
        !IwlFindIe(Bss->Ies, Bss->IeLength, IWL_EID_SUPPORTED_RATES))
        return FALSE;
    if (!Secure)
        return !(Bss->Capability & IWL_CAP_PRIVACY);
    Rsn = IwlFindIe(Bss->Ies, Bss->IeLength, IWL_EID_RSN);
    return Rsn && IwlRsnAcceptable(Rsn);
}

/*
 * The strongest recent BSS in the scan cache whose SSID is the wanted one (length 0 = any) and
 * whose address is Bssid (NULL = any), that IwlBssUsable accepts.
 */
BOOLEAN
IwlPickBss(IWL_DEVICE *Dev, const UCHAR *Ssid, ULONG SsidLength, const UCHAR *Bssid, BOOLEAN Secure, IWL_BSS *Out)
{
    ULONGLONG Now = KeQueryInterruptTime();
    BOOLEAN Found = FALSE;
    ULONG i;

    NdisAcquireSpinLock(&Dev->Lock);
    for (i = 0; i < Dev->BssCount; i++)
    {
        const IWL_BSS *Bss = &Dev->Bss[i];
        const UCHAR *Element;

        if (Now - Bss->LastSeen > IWL_BSS_EXPIRY_100NS || (Bssid && !RtlEqualMemory(Bss->Bssid, Bssid, 6)) ||
            (Found && Bss->Rssi <= Out->Rssi) || !IwlBssUsable(Bss, Secure))
            continue;
        if (SsidLength)
        {
            Element = IwlFindIe(Bss->Ies, Bss->IeLength, IWL_EID_SSID);
            if (!Element || Element[1] != SsidLength || !RtlEqualMemory(Element + 2, Ssid, SsidLength))
                continue;
        }
        *Out = *Bss;
        Found = TRUE;
    }
    NdisReleaseSpinLock(&Dev->Lock);
    return Found;
}

/* The 24-byte management header: Bssid is addr1 and addr3 (frames to the AP), we are addr2; the sequence number is the firmware's */
static
VOID
IwlPutMgmtHeader(PUCHAR Frame, UCHAR FrameControl, const UCHAR *Own, const UCHAR *Bssid)
{
    RtlZeroMemory(Frame, IWL_HDR_SIZE_NONQOS);
    Frame[0] = FrameControl;
    RtlCopyMemory(Frame + 4, Bssid, 6);
    RtlCopyMemory(Frame + 10, Own, 6);
    RtlCopyMemory(Frame + 16, Bssid, 6);
}

/* Open-system authentication, transaction 1: algorithm 0, sequence 1, status 0 */
ULONG
IwlBuildAuthFrame(PUCHAR Frame, const UCHAR *Own, const UCHAR *Bssid)
{
    IwlPutMgmtHeader(Frame, IWL_FC_AUTH, Own, Bssid);
    IwlPut16(Frame + 24, 0);
    IwlPut16(Frame + 26, 1);
    IwlPut16(Frame + 28, 0);
    return 30;
}

ULONG
IwlBuildDeauthFrame(PUCHAR Frame, const UCHAR *Own, const UCHAR *Bssid, ULONG Reason)
{
    IwlPutMgmtHeader(Frame, IWL_FC_DEAUTH, Own, Bssid);
    IwlPut16(Frame + 24, Reason);
    return 26;
}

static
BOOLEAN
IwlPutIe(PUCHAR Frame, ULONG Max, PULONG Position, const UCHAR *Element)
{
    ULONG Size = 2 + Element[1];

    if (*Position + Size > Max)
        return FALSE;
    RtlCopyMemory(Frame + *Position, Element, Size);
    *Position += Size;
    return TRUE;
}

/* A rates element of the AP without its BSS membership selectors (values 123 to 127: HT, VHT, ...), which are not rates; nothing left means no element */
static
BOOLEAN
IwlPutRates(PUCHAR Frame, ULONG Max, PULONG Position, const UCHAR *Element)
{
    UCHAR Copy[2 + IWL_MAX_RATES_ELEMENT];
    ULONG i, Count = 0;

    if (!Element)
        return TRUE;
    for (i = 0; i < Element[1]; i++)
    {
        if ((Element[2 + i] & 0x7F) < 123)
            Copy[2 + Count++] = Element[2 + i];
    }
    if (!Count)
        return TRUE;
    Copy[0] = Element[0];
    Copy[1] = (UCHAR)Count;
    return IwlPutIe(Frame, Max, Position, Copy);
}

/*
 * Association request: ESS, the AP's short preamble and short slot, listen interval 1, the SSID, the AP's
 * (extended) supported rates and, for WPA2-PSK, the RSN element. Returns the frame length, 0 if it
 * does not fit in Max bytes.
 */
ULONG
IwlBuildAssocRequest(PUCHAR Frame, ULONG Max, const UCHAR *Own, const IWL_BSS *Bss, const UCHAR *Ssid, ULONG SsidLength, BOOLEAN Secure)
{
    UCHAR SsidElement[2 + IWL_MAX_SSID_LENGTH];
    ULONG Position = 28;

    if (Max < Position)
        return 0;
    IwlPutMgmtHeader(Frame, IWL_FC_ASSOC_REQUEST, Own, Bss->Bssid);
    IwlPut16(Frame + 24, IWL_CAP_ESS | (Bss->Capability & (IWL_CAP_SHORT_PREAMBLE | IWL_CAP_SHORT_SLOT_TIME)));
    IwlPut16(Frame + 26, IWL_LISTEN_INTERVAL);

    SsidElement[0] = IWL_EID_SSID;
    SsidElement[1] = (UCHAR)SsidLength;
    RtlCopyMemory(SsidElement + 2, Ssid, SsidLength);
    if (!IwlPutIe(Frame, Max, &Position, SsidElement) ||
        !IwlPutRates(Frame, Max, &Position, IwlFindIe(Bss->Ies, Bss->IeLength, IWL_EID_SUPPORTED_RATES)) ||
        !IwlPutRates(Frame, Max, &Position, IwlFindIe(Bss->Ies, Bss->IeLength, IWL_EID_EXT_SUPPORTED_RATES)) ||
        (Secure && !IwlPutIe(Frame, Max, &Position, IwlRsnOurs)))
        return 0;
    return Position;
}

/* The authentication response from Bssid (algorithm 0, sequence 2); Status is the result code */
BOOLEAN
IwlParseAuthResponse(const UCHAR *Frame, ULONG Length, const UCHAR *Bssid, PULONG Status)
{
    if (Length < 30 || (Frame[0] & 0xFC) != IWL_FC_AUTH || !RtlEqualMemory(Frame + 10, Bssid, 6) ||
        IwlGet16(Frame + 24) != 0 || IwlGet16(Frame + 26) != 2)
        return FALSE;
    *Status = IwlGet16(Frame + 28);
    return TRUE;
}

/* The (re)association response from Bssid: the result code and the association id (the two top bits of the field are set by the AP and are not part of it) */
BOOLEAN
IwlParseAssocResponse(const UCHAR *Frame, ULONG Length, const UCHAR *Bssid, PULONG Status, PULONG Aid)
{
    ULONG Fc = Frame[0] & 0xFC;

    if (Length < 30 || (Fc != IWL_FC_ASSOC_RESPONSE && Fc != IWL_FC_REASSOC_RESPONSE) ||
        !RtlEqualMemory(Frame + 10, Bssid, 6))
        return FALSE;
    *Status = IwlGet16(Frame + 26);
    *Aid = IwlGet16(Frame + 28) & 0x3FFF;
    return TRUE;
}

/* A deauthentication or disassociation from Bssid and its reason code */
BOOLEAN
IwlParseLeave(const UCHAR *Frame, ULONG Length, const UCHAR *Bssid, PULONG Reason)
{
    ULONG Fc = Frame[0] & 0xFC;

    if (Length < 26 || (Fc != IWL_FC_DEAUTH && Fc != IWL_FC_DISASSOC) || !RtlEqualMemory(Frame + 10, Bssid, 6))
        return FALSE;
    *Reason = IwlGet16(Frame + 24);
    return TRUE;
}

/*
 * iwl_mvm_set_fw_dtim_tbtt from a beacon of the AP: the TIM element says how many beacon intervals
 * remain until the DTIM beacon, so the DTIM time is this beacon's TSF and device clock plus that
 * many intervals. Needs a beacon (a probe response has no TIM).
 */
BOOLEAN
IwlBuildMacAssoc(IWL_MAC_ASSOC *Out, const IWL_BSS *Beacon, ULONG Aid)
{
    const UCHAR *Tim = Beacon->IsBeacon ? IwlFindIe(Beacon->Ies, Beacon->IeLength, IWL_EID_TIM) : NULL;
    ULONGLONG Offset;

    if (!Tim || Tim[1] < 4 || !Tim[3] || !Beacon->BeaconPeriod)
        return FALSE;
    Offset = (ULONGLONG)Tim[2] * Beacon->BeaconPeriod * 1024;
    Out->Aid = Aid;
    Out->BeaconInterval = Beacon->BeaconPeriod;
    Out->DtimPeriod = Tim[3];
    Out->ListenInterval = IWL_LISTEN_INTERVAL;
    Out->DtimTsf = Beacon->Timestamp + Offset;
    Out->DtimTime = Beacon->DeviceTime + (ULONG)Offset;
    Out->BeaconArriveTime = Beacon->DeviceTime;
    return TRUE;
}

/*
 * An EAPOL frame from the AP as the air has it: a data or QoS data frame, From-DS only, not
 * protected, whose LLC/SNAP header is the one of ethertype 0x888E. Returns the length of the MAC
 * header (24, 26 with the QoS control field), or 0 for any other frame.
 */
ULONG
IwlEapolDataOffset(const UCHAR *Frame, ULONG Length)
{
    ULONG Fc = Frame[0] & 0xFC;
    ULONG Header = IWL_HDR_SIZE_NONQOS + (Fc == IWL_FC_QOS_DATA ? 2 : 0);

    if ((Fc != IWL_FC_DATA && Fc != IWL_FC_QOS_DATA) || (Frame[1] & 0x43) != 0x02 ||
        Length < Header + sizeof(IwlEapolSnap) || !RtlEqualMemory(Frame + Header, IwlEapolSnap, sizeof(IwlEapolSnap)))
        return 0;
    return Header;
}

/*
 * The frame as nwifi takes it from the miniport (NwifiTranslateRxFrame): the same frame without the
 * QoS control field, as a plain data frame. Header is where the payload starts in In (the MAC header,
 * 24 or 26 bytes, and any CCMP header); Out holds Length bytes at most.
 * Returns the length of Out.
 */
ULONG
IwlBuildEapolRx(PUCHAR Out, const UCHAR *In, ULONG Length, ULONG Header)
{
    RtlCopyMemory(Out, In, IWL_HDR_SIZE_NONQOS);
    Out[0] = IWL_FC_DATA;
    Out[1] = In[1] & 0x7F;
    RtlCopyMemory(Out + IWL_HDR_SIZE_NONQOS, In + Header, Length - Header);
    return Length - Header + IWL_HDR_SIZE_NONQOS;
}

#define IWL_RX_STATUS_MIC_OK        0x40        /* RX_MPDU_RES_STATUS_MIC_OK, fw_api_rx.h */
#define IWL_RX_STATUS_ENC_MASK      0x700       /* RX_MPDU_RES_STATUS_SEC_ENC_MSK */
#define IWL_RX_STATUS_ENC_CCM       0x200       /* RX_MPDU_RES_STATUS_SEC_CCM_ENC */

/*
 * A data frame from the AP, as the 7000 ucode hands it over (a decrypted frame keeps its CCMP header
 * and MIC), turned into the plain 802.11 data frame nwifi takes: protected bit, CCMP header, MIC and
 * QoS control gone. Returns IWL_RX_DATA_OK with Out (Length bytes at most) and its length in OutLength,
 * or the reason to drop the frame. Status is the Rx status word, Length at least 24.
 */
ULONG
IwlBuildDataRx(PUCHAR Out, const UCHAR *Frame, ULONG Length, ULONG Status, const UCHAR *Own, const UCHAR *Bssid,
               BOOLEAN Secure, PULONG OutLength)
{
    ULONG Header = IWL_HDR_SIZE_NONQOS + ((Frame[0] & 0xFC) == IWL_FC_QOS_DATA ? 2 : 0);
    ULONG Crypt = 0;

    if (Length < Header)
        return IWL_RX_DATA_SHORT;
    if ((Frame[1] & 0x03) != 0x02 || !RtlEqualMemory(Frame + 10, Bssid, 6) ||
        (!(Frame[4] & 1) && !RtlEqualMemory(Frame + 4, Own, 6)) || RtlEqualMemory(Frame + 16, Own, 6))
        return IWL_RX_DATA_IGNORED;
    if ((Frame[1] & 0x04) || (Frame[22] & 0x0F))
        return IWL_RX_DATA_FRAGMENT;
    if (Header != IWL_HDR_SIZE_NONQOS)
    {
        if (Frame[24] & 0x80)
            return IWL_RX_DATA_AMSDU;
        if (Frame[1] & 0x80)
            return IWL_RX_DATA_HTC;
    }

    if (Frame[1] & 0x40)
    {
        if ((Status & IWL_RX_STATUS_ENC_MASK) != IWL_RX_STATUS_ENC_CCM || !(Status & IWL_RX_STATUS_MIC_OK))
            return IWL_RX_DATA_DECRYPT;
        Crypt = IWL_CCMP_HEADER_LENGTH;
    }
    else if (Secure && !IwlEapolDataOffset(Frame, Length))
        return IWL_RX_DATA_CLEAR;

    if (Length < Header + Crypt + sizeof(IwlEapolSnap) + (Crypt ? IWL_CCMP_MIC_LENGTH : 0))
        return IWL_RX_DATA_SHORT;

    *OutLength = IwlBuildEapolRx(Out, Frame, Length - (Crypt ? IWL_CCMP_MIC_LENGTH : 0), Header + Crypt);
    Out[1] &= ~0x40;
    return IWL_RX_DATA_OK;
}

/*
 * What the miniport sends: nwifi's data frame, a non-QoS, unprotected To-DS data frame from this
 * station to the AP with an LLC/SNAP header. Nothing else goes out.
 */
BOOLEAN
IwlDataTxOk(const UCHAR *Frame, ULONG Length, const UCHAR *Own, const UCHAR *Bssid)
{
    return Length >= IWL_HDR_SIZE_NONQOS + sizeof(IwlEapolSnap) && Frame[0] == IWL_FC_DATA && Frame[1] == 0x01 &&
           RtlEqualMemory(Frame + 4, Bssid, 6) && RtlEqualMemory(Frame + 10, Own, 6);
}

/*
 * How a frame IwlDataTxOk took leaves: encrypted with the pairwise key once there is one, except EAPOL that
 * nwifi sends exempt (the first handshake, and message 3 again; a rekey it answers encrypted). On a secure
 * connection data before the key is refused (returns FALSE) so nothing leaks in the clear.
 */
BOOLEAN
IwlDataTxProtect(BOOLEAN Eapol, BOOLEAN Exempt, BOOLEAN Secure, BOOLEAN PairwiseKey, PBOOLEAN Protect)
{
    *Protect = PairwiseKey && !(Eapol && Exempt);
    return Eapol || PairwiseKey || !Secure;
}

/* ---- the connect thread: needs the NT kernel and the card, built only ---- */

#define IWL_AUTH_TIMEOUT_MS         200
#define IWL_ASSOC_TIMEOUT_MS        500
#define IWL_BEACON_TIMEOUT_MS       1000
#define IWL_TE_START_TIMEOUT_MS     100
#define IWL_MGMT_TRIES              3
#define IWL_DEAUTH_SETTLE_US        20000

typedef struct _IWL_CONNECTION
{
    IWL_BSS Bss;
    UCHAR Ssid[IWL_MAX_SSID_LENGTH];
    ULONG SsidLength;
    ULONG Aid;
    UCHAR Request[IWL_ASSOC_REQ_MAX];
    ULONG RequestLength;
    UCHAR Response[IWL_MLME_FRAME_MAX];
    ULONG ResponseLength;
} IWL_CONNECTION;

static
VOID
IwlIndicate(IWL_DEVICE *Dev, NDIS_STATUS Code, PVOID Buffer, ULONG Size)
{
    NDIS_STATUS_INDICATION Indication;

    RtlZeroMemory(&Indication, sizeof(Indication));
    Indication.Header.Type = NDIS_OBJECT_TYPE_STATUS_INDICATION;
    Indication.Header.Revision = NDIS_STATUS_INDICATION_REVISION_1;
    Indication.Header.Size = sizeof(Indication);
    Indication.SourceHandle = Dev->AdapterHandle;
    Indication.StatusCode = Code;
    Indication.StatusBuffer = Buffer;
    Indication.StatusBufferSize = Size;
    NdisMIndicateStatusEx(Dev->AdapterHandle, &Indication);
}

/* nwifi takes the link speed of its media-connect state from this indication */
static
VOID
IwlIndicateLinkState(IWL_DEVICE *Dev, BOOLEAN Connected)
{
    NDIS_LINK_STATE State;

    IwlFillLinkState(&State, Connected, Dev->LinkSpeed);
    IwlIndicate(Dev, NDIS_STATUS_LINK_STATE, &State, sizeof(State));
}

/* The signal of the AP as the beacon had it when we chose it: nothing measures it while connected yet */
static
VOID
IwlIndicateLinkQuality(IWL_DEVICE *Dev, const UCHAR *Bssid, LONG Rssi)
{
    struct
    {
        DOT11_LINK_QUALITY_PARAMETERS Params;
        DOT11_LINK_QUALITY_ENTRY Entry;
    } Quality;

    RtlZeroMemory(&Quality, sizeof(Quality));
    Quality.Params.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    Quality.Params.Header.Revision = DOT11_LINK_QUALITY_PARAMETERS_REVISION_1;
    Quality.Params.Header.Size = sizeof(Quality.Params);
    Quality.Params.uLinkQualityListSize = 1;
    Quality.Params.uLinkQualityListOffset = sizeof(Quality.Params);
    RtlCopyMemory(Quality.Entry.PeerMacAddr, Bssid, 6);
    Quality.Entry.ucLinkQuality = IwlLinkQuality(Rssi);
    IwlIndicate(Dev, NDIS_STATUS_DOT11_LINK_QUALITY, &Quality, sizeof(Quality));
}

static
VOID
IwlIndicateConnectionComplete(IWL_DEVICE *Dev, ULONG Status)
{
    DOT11_CONNECTION_COMPLETION_PARAMETERS Params;

    RtlZeroMemory(&Params, sizeof(Params));
    Params.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    Params.Header.Revision = DOT11_CONNECTION_COMPLETION_PARAMETERS_REVISION_1;
    Params.Header.Size = sizeof(Params);
    Params.uStatus = Status;
    IwlIndicate(Dev, NDIS_STATUS_DOT11_CONNECTION_COMPLETION, &Params, sizeof(Params));
}

static
VOID
IwlIndicateAssociationStart(IWL_DEVICE *Dev, const IWL_CONNECTION *Conn)
{
    DOT11_ASSOCIATION_START_PARAMETERS Params;

    RtlZeroMemory(&Params, sizeof(Params));
    Params.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    Params.Header.Revision = DOT11_ASSOCIATION_START_PARAMETERS_REVISION_1;
    Params.Header.Size = sizeof(Params);
    RtlCopyMemory(Params.MacAddr, Conn->Bss.Bssid, 6);
    Params.SSID.uSSIDLength = Conn->SsidLength;
    RtlCopyMemory(Params.SSID.ucSSID, Conn->Ssid, Conn->SsidLength);
    IwlIndicate(Dev, NDIS_STATUS_DOT11_ASSOCIATION_START, &Params, sizeof(Params));
}

/*
 * ASSOCIATION_COMPLETION: the parameters, then the body of the request and of the response (after
 * the 24-byte header, which is where nwifi looks for the fixed fields and the elements) and one
 * ULONG with the active PHY id 0. Open networks are authorized now; for WPA2-PSK nwifi runs the
 * 4-way handshake and authorizes the port itself.
 */
static
VOID
IwlIndicateAssociationComplete(IWL_DEVICE *Dev, const IWL_CONNECTION *Conn, BOOLEAN Secure)
{
    ULONG RequestSize = Conn->RequestLength - IWL_HDR_SIZE_NONQOS;
    ULONG ResponseSize = Conn->ResponseLength - IWL_HDR_SIZE_NONQOS;
    ULONG Total = sizeof(DOT11_ASSOCIATION_COMPLETION_PARAMETERS) + RequestSize + ResponseSize + sizeof(ULONG);
    PDOT11_ASSOCIATION_COMPLETION_PARAMETERS Params = ExAllocatePoolWithTag(NonPagedPool, Total, IWL_TAG);
    PUCHAR Cursor;

    if (!Params)
        return;
    RtlZeroMemory(Params, Total);
    Params->Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
#if (NTDDI_VERSION >= NTDDI_WIN8)
    Params->Header.Revision = DOT11_ASSOCIATION_COMPLETION_PARAMETERS_REVISION_2;
#else
    Params->Header.Revision = DOT11_ASSOCIATION_COMPLETION_PARAMETERS_REVISION_1;
#endif
    Params->Header.Size = sizeof(*Params);
    RtlCopyMemory(Params->MacAddr, Conn->Bss.Bssid, 6);
    Params->uStatus = DOT11_ASSOC_STATUS_SUCCESS;

    Cursor = (PUCHAR)(Params + 1);
    Params->uAssocReqOffset = (ULONG)(Cursor - (PUCHAR)Params);
    Params->uAssocReqSize = RequestSize;
    RtlCopyMemory(Cursor, Conn->Request + IWL_HDR_SIZE_NONQOS, RequestSize);
    Cursor += RequestSize;
    Params->uAssocRespOffset = (ULONG)(Cursor - (PUCHAR)Params);
    Params->uAssocRespSize = ResponseSize;
    RtlCopyMemory(Cursor, Conn->Response + IWL_HDR_SIZE_NONQOS, ResponseSize);
    Cursor += ResponseSize;
    Params->uActivePhyListOffset = (ULONG)(Cursor - (PUCHAR)Params);
    Params->uActivePhyListSize = sizeof(ULONG);
    *(PULONG)Cursor = 0;

    Params->AuthAlgo = Dev->AuthAlgorithm;
    Params->UnicastCipher = Dev->UnicastCipher;
    Params->MulticastCipher = Dev->MulticastCipher;
    Params->DSInfo = DOT11_DS_UNKNOWN;
    Params->bPortAuthorized = !Secure;
    IwlIndicate(Dev, NDIS_STATUS_DOT11_ASSOCIATION_COMPLETION, Params, Total);
    ExFreePoolWithTag(Params, IWL_TAG);
}

static
BOOLEAN
IwlCancelled(const IWL_DEVICE *Dev)
{
    return Dev->DisconnectQueued || Dev->StopScanThread;
}

/* iwl_mvm_stop_session_protection: remove the event if it is still there */
static
VOID
IwlUnprotectSession(IWL_DEVICE *Dev)
{
    UCHAR Cmd[IWL_TE_CMD_SIZE];

    if (!Dev->TeUid)
        return;
    if (Dev->TeEndUid != Dev->TeUid)
    {
        IwlBuildTimeEventCmd(Cmd, IWL_TE_ACTION_REMOVE, Dev->TeUid);
        IwlSendCommand(Dev, IWL_TIME_EVENT_CMD, Cmd, sizeof(Cmd), NULL, 0, NULL, 0, NULL);
    }
    Dev->TeUid = 0;
}

/*
 * iwl_mvm_protect_session before each frame the station sends to the AP: keeps the radio on the
 * AP's channel for the exchange. An event with at least the minimum time left is kept, otherwise
 * it is replaced. Returns once the firmware reports the event started, or after a short wait
 * (Linux does not wait for it here at all).
 */
static
NDIS_STATUS
IwlProtectSession(IWL_DEVICE *Dev)
{
    UCHAR Cmd[IWL_TE_CMD_SIZE];
    UCHAR Response[16];
    ULONG ResponseLength = 0, Waited;
    NDIS_STATUS Status;

    if (IwlSessionProtected(Dev, IWL_TE_MIN_TU))
        return NDIS_STATUS_SUCCESS;

    IwlUnprotectSession(Dev);
    IwlBuildTimeEventCmd(Cmd, IWL_TE_ACTION_ADD, IWL_TE_BSS_STA_AGGRESSIVE_ASSOC);
    Status = IwlSendCommand(Dev, IWL_TIME_EVENT_CMD, Cmd, sizeof(Cmd), NULL, 0, Response, sizeof(Response), &ResponseLength);
    if (Status != NDIS_STATUS_SUCCESS)
        return Status;
    if (ResponseLength < IWL_TE_RESP_UNIQUE_ID + 4)
        return NDIS_STATUS_FAILURE;

    Dev->TeUid = IwlGet32(Response + IWL_TE_RESP_UNIQUE_ID);
    for (Waited = 0; Waited < IWL_TE_START_TIMEOUT_MS && !IwlSessionProtected(Dev, 0); Waited++)
        NdisMSleep(1000);
    if (Waited == IWL_TE_START_TIMEOUT_MS)
        DPRINT1("IWL7000: the session protection event did not report starting, going on\n");
    return NDIS_STATUS_SUCCESS;
}

/* Waits for a frame from Bssid with frame control Fc; every other queued frame is dropped */
static
BOOLEAN
IwlWaitFrame(IWL_DEVICE *Dev, const UCHAR *Bssid, ULONG Fc1, ULONG Fc2, ULONG TimeoutMs, PUCHAR Frame, PULONG Length)
{
    ULONG Waited;

    for (Waited = 0; Waited < TimeoutMs && !IwlCancelled(Dev); Waited++)
    {
        ULONG Size;

        while ((Size = IwlMlmeGetFrame(Dev, Frame)) != 0)
        {
            ULONG Fc = Frame[0] & 0xFC;

            if ((Fc == Fc1 || Fc == Fc2) && RtlEqualMemory(Frame + 10, Bssid, 6))
            {
                *Length = Size;
                return TRUE;
            }
        }
        NdisMSleep(1000);
    }
    return FALSE;
}

static
BOOLEAN
IwlAuthenticate(IWL_DEVICE *Dev, const IWL_CONNECTION *Conn)
{
    UCHAR Frame[30], Response[IWL_MLME_FRAME_MAX];
    ULONG Try, Length, Status;
    ULONG Size = IwlBuildAuthFrame(Frame, Dev->MacAddress, Conn->Bss.Bssid);

    for (Try = 0; Try < IWL_MGMT_TRIES && !IwlCancelled(Dev); Try++)
    {
        if (IwlProtectSession(Dev) != NDIS_STATUS_SUCCESS)
            return FALSE;
        if (IwlTxFrame(Dev, Frame, Size, IWL_AP_STA_ID, Conn->Bss.Channel > 14, FALSE, FALSE) != NDIS_STATUS_SUCCESS)
            return FALSE;
        if (IwlWaitFrame(Dev, Conn->Bss.Bssid, IWL_FC_AUTH, IWL_FC_AUTH, IWL_AUTH_TIMEOUT_MS, Response, &Length))
        {
            if (!IwlParseAuthResponse(Response, Length, Conn->Bss.Bssid, &Status))
                continue;
            if (Status)
                DPRINT1("IWL7000: the AP refused authentication, status %lu\n", Status);
            return Status == 0;
        }
    }
    DPRINT1("IWL7000: no authentication response\n");
    return FALSE;
}

static
BOOLEAN
IwlAssociate(IWL_DEVICE *Dev, IWL_CONNECTION *Conn)
{
    ULONG Try, Status;

    for (Try = 0; Try < IWL_MGMT_TRIES && !IwlCancelled(Dev); Try++)
    {
        if (IwlProtectSession(Dev) != NDIS_STATUS_SUCCESS)
            return FALSE;
        if (IwlTxFrame(Dev, Conn->Request, Conn->RequestLength, IWL_AP_STA_ID, Conn->Bss.Channel > 14, FALSE, FALSE) != NDIS_STATUS_SUCCESS)
            return FALSE;
        if (IwlWaitFrame(Dev, Conn->Bss.Bssid, IWL_FC_ASSOC_RESPONSE, IWL_FC_REASSOC_RESPONSE, IWL_ASSOC_TIMEOUT_MS,
                         Conn->Response, &Conn->ResponseLength))
        {
            if (!IwlParseAssocResponse(Conn->Response, Conn->ResponseLength, Conn->Bss.Bssid, &Status, &Conn->Aid))
                continue;
            if (Status)
                DPRINT1("IWL7000: the AP refused association, status %lu\n", Status);
            return Status == 0;
        }
    }
    DPRINT1("IWL7000: no association response\n");
    return FALSE;
}

/* A beacon of the AP that arrived after Since, from the scan cache */
static
BOOLEAN
IwlWaitBeacon(IWL_DEVICE *Dev, const UCHAR *Bssid, ULONGLONG Since, IWL_BSS *Out)
{
    ULONG Waited, i;

    for (Waited = 0; Waited < IWL_BEACON_TIMEOUT_MS && !IwlCancelled(Dev); Waited++)
    {
        NdisAcquireSpinLock(&Dev->Lock);
        for (i = 0; i < Dev->BssCount; i++)
        {
            if (Dev->Bss[i].IsBeacon && Dev->Bss[i].LastSeen > Since && RtlEqualMemory(Dev->Bss[i].Bssid, Bssid, 6))
            {
                *Out = Dev->Bss[i];
                NdisReleaseSpinLock(&Dev->Lock);
                return TRUE;
            }
        }
        NdisReleaseSpinLock(&Dev->Lock);
        if (IwlProtectSession(Dev) != NDIS_STATUS_SUCCESS)
            return FALSE;
        NdisMSleep(1000);
    }
    DPRINT1("IWL7000: no beacon from the AP after association\n");
    return FALSE;
}

/* Station and event removal and the MAC back to unassociated; the PHY context and binding stay for the next connection */
static
VOID
IwlLeave(IWL_DEVICE *Dev, BOOLEAN SendDeauth)
{
    BOOLEAN Connected;

    if (Dev->ApStaAdded)
    {
        if (SendDeauth)
        {
            UCHAR Frame[26];
            ULONG Size = IwlBuildDeauthFrame(Frame, Dev->MacAddress, Dev->ConnBssid, IWL_REASON_LEAVING);

            IwlTxFrame(Dev, Frame, Size, IWL_AP_STA_ID, Dev->ConnChannel > 14, FALSE, FALSE);
            NdisMSleep(IWL_DEAUTH_SETTLE_US);   /* the frame must be out before the station goes: there is no Tx flush yet */
        }
        IwlRemoveApSta(Dev);
        Dev->ApStaAdded = FALSE;
    }
    Connected = Dev->MlmeState == IWL_MLME_CONNECTED;
    IwlUnprotectSession(Dev);
    IwlSetMacContext(Dev, NULL, NULL);
    NdisAcquireSpinLock(&Dev->Tx.BssLock);
    InterlockedExchange(&Dev->LqValid, 0);
    InterlockedExchange(&Dev->PairwiseKey, 0);
    RtlSecureZeroMemory(Dev->PtkKey, sizeof(Dev->PtkKey));
    NdisReleaseSpinLock(&Dev->Tx.BssLock);
    InterlockedExchange(&Dev->MlmeState, IWL_MLME_IDLE);
    InterlockedExchange(&Dev->LinkSpeed, 0);
    if (Connected)
        IwlIndicateLinkState(Dev, FALSE);
}

/* The rates for the AP station once it is associated; without them data stays at the lowest rate */
static
VOID
IwlSetLq(IWL_DEVICE *Dev, const IWL_BSS *Bss)
{
    UCHAR Cmd[IWL_LQ_CMD_SIZE];
    BOOLEAN Is5Ghz = Bss->Channel > 14;
    ULONG Size = IwlBuildLqCmd(Cmd, IWL_AP_STA_ID, IwlLegacyRateMask(Bss->Ies, Bss->IeLength, Is5Ghz), Bss->Rssi,
                               IwlValidTxAnt(Dev, Dev->Fw));

    if (Size && IwlSendCommand(Dev, IWL_LQ_CMD, Cmd, Size, NULL, 0, NULL, 0, NULL) == NDIS_STATUS_SUCCESS)
    {
        InterlockedExchange(&Dev->LqValid, 1);
        InterlockedExchange(&Dev->LinkSpeed, IwlLqLinkSpeed(Cmd));
    }
    else
    {
        DPRINT1("IWL7000: no link quality table, data stays at the lowest rate\n");
        InterlockedExchange(&Dev->LinkSpeed, Is5Ghz ? 60000 : 10000);
    }
}

/* The steps of iwl_mvm_mac_sta_state for a new station, in Linux's order; returns a DOT11_ASSOC_STATUS */
static
ULONG
IwlConnectSteps(IWL_DEVICE *Dev, IWL_CONNECTION *Conn, BOOLEAN Secure)
{
    IWL_MAC_ASSOC MacAssoc;
    IWL_BSS Beacon;
    ULONGLONG Since;

    if (IwlSetPhyContext(Dev, Conn->Bss.Channel) != NDIS_STATUS_SUCCESS || IwlAddBinding(Dev) != NDIS_STATUS_SUCCESS ||
        IwlSetMacContext(Dev, Conn->Bss.Bssid, NULL) != NDIS_STATUS_SUCCESS)
    {
        DPRINT1("IWL7000: PHY context, binding or MAC context failed\n");
        return DOT11_ASSOC_STATUS_FAILURE;
    }
    RtlCopyMemory(Dev->ConnBssid, Conn->Bss.Bssid, 6);
    Dev->ConnChannel = Conn->Bss.Channel;

    if (IwlProtectSession(Dev) != NDIS_STATUS_SUCCESS || IwlSetApSta(Dev, Conn->Bss.Bssid, 0, FALSE) != NDIS_STATUS_SUCCESS)
    {
        DPRINT1("IWL7000: session protection or the AP station failed\n");
        return DOT11_ASSOC_STATUS_FAILURE;
    }
    Dev->ApStaAdded = TRUE;

    if (!IwlAuthenticate(Dev, Conn))
        return DOT11_ASSOC_STATUS_FAILURE;

    Conn->RequestLength = IwlBuildAssocRequest(Conn->Request, sizeof(Conn->Request), Dev->MacAddress, &Conn->Bss,
                                               Conn->Ssid, Conn->SsidLength, Secure);
    if (!Conn->RequestLength || !IwlAssociate(Dev, Conn))
        return DOT11_ASSOC_STATUS_FAILURE;

    Since = KeQueryInterruptTime();
    if (IwlSetApSta(Dev, Conn->Bss.Bssid, Conn->Aid, TRUE) != NDIS_STATUS_SUCCESS ||
        !IwlWaitBeacon(Dev, Conn->Bss.Bssid, Since, &Beacon) || !IwlBuildMacAssoc(&MacAssoc, &Beacon, Conn->Aid) ||
        IwlSetMacContext(Dev, Conn->Bss.Bssid, &MacAssoc) != NDIS_STATUS_SUCCESS)
    {
        DPRINT1("IWL7000: could not mark the station associated\n");
        return DOT11_ASSOC_STATUS_FAILURE;
    }

    IwlSetLq(Dev, &Conn->Bss);
    IwlUnprotectSession(Dev);
    return DOT11_ASSOC_STATUS_SUCCESS;
}

/*
 * OID_DOT11_CONNECT_REQUEST: pick the BSS from the scan cache (scanning for it when it is not
 * there), run the steps, and report with ASSOCIATION_START, ASSOCIATION_COMPLETION and
 * CONNECTION_COMPLETION. A disconnect request that arrives meanwhile cancels it silently.
 */
static
VOID
IwlConnect(IWL_DEVICE *Dev)
{
    IWL_CONNECTION *Conn = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Conn), IWL_TAG);
    UCHAR WantedSsid[IWL_MAX_SSID_LENGTH], WantedBssid[6];
    ULONG WantedSsidLength, Status;
    BOOLEAN HaveBssid, Secure, Found;
    const UCHAR *SsidElement;

    if (!Conn)
    {
        InterlockedExchange(&Dev->MlmeState, IWL_MLME_IDLE);
        IwlIndicateConnectionComplete(Dev, DOT11_CONNECTION_STATUS_FAILURE);
        return;
    }

    NdisAcquireSpinLock(&Dev->Lock);
    WantedSsidLength = Dev->DesiredSsidLength;
    RtlCopyMemory(WantedSsid, Dev->DesiredSsid, sizeof(WantedSsid));
    HaveBssid = Dev->HaveDesiredBssid;
    RtlCopyMemory(WantedBssid, Dev->DesiredBssid, 6);
    Secure = Dev->AuthAlgorithm != DOT11_AUTH_ALGO_80211_OPEN;
    NdisReleaseSpinLock(&Dev->Lock);

    Found = IwlPickBss(Dev, WantedSsid, WantedSsidLength, HaveBssid ? WantedBssid : NULL, Secure, &Conn->Bss);
    if (!Found && !IwlCancelled(Dev))
    {
        IWL_SCAN_PARAMS Params = {0};

        Params.NumSsids = 1;
        Params.SsidLength[0] = WantedSsidLength;
        RtlCopyMemory(Params.Ssid[0], WantedSsid, WantedSsidLength);
        IwlScan(Dev, Dev->Fw, &Params);
        Found = IwlPickBss(Dev, WantedSsid, WantedSsidLength, HaveBssid ? WantedBssid : NULL, Secure, &Conn->Bss);
    }

    if (!Found || IwlCancelled(Dev))
        Status = DOT11_CONNECTION_STATUS_CANDIDATE_LIST_EXHAUSTED;
    else
    {
        /* the SSID to associate with is the BSS's own when it sends one, else the wanted one (a hidden network) */
        SsidElement = IwlFindIe(Conn->Bss.Ies, Conn->Bss.IeLength, IWL_EID_SSID);
        if (SsidElement && SsidElement[1])
        {
            Conn->SsidLength = SsidElement[1];
            RtlCopyMemory(Conn->Ssid, SsidElement + 2, Conn->SsidLength);
        }
        else
        {
            Conn->SsidLength = WantedSsidLength;
            RtlCopyMemory(Conn->Ssid, WantedSsid, WantedSsidLength);
        }

        IwlMlmeFlushFrames(Dev);
        IwlIndicateAssociationStart(Dev, Conn);
        Status = IwlConnectSteps(Dev, Conn, Secure);
    }

    if (Status != DOT11_ASSOC_STATUS_SUCCESS)
    {
        IwlLeave(Dev, Dev->ApStaAdded);
        if (!InterlockedExchange(&Dev->DisconnectQueued, 0))
            IwlIndicateConnectionComplete(Dev, Status);
    }
    else
    {
        Dev->ConnSecure = Secure;
        InterlockedExchange(&Dev->MlmeState, IWL_MLME_CONNECTED);
        IwlIndicateLinkState(Dev, TRUE);
        IwlIndicateAssociationComplete(Dev, Conn, Secure);
        IwlIndicateConnectionComplete(Dev, DOT11_CONNECTION_STATUS_SUCCESS);
        IwlIndicateLinkQuality(Dev, Conn->Bss.Bssid, Conn->Bss.Rssi);
    }
    ExFreePoolWithTag(Conn, IWL_TAG);
}

/*
 * A data frame from the AP (EAPOL included), straight from the Rx DPC: IwlBuildDataRx makes the plain
 * 802.11 frame nwifi takes, which goes up in a net buffer list of its own from the device pool; a drop
 * is counted in Dev->RxData. IwlFreeRxNbl frees the list when nwifi returns it, which a pause and a
 * halt wait for. The buffer and MDL are kept in the list's context.
 */
typedef struct _IWL_RX_NBL_CONTEXT
{
    PUCHAR Buffer;
    PMDL Mdl;
} IWL_RX_NBL_CONTEXT;

/*
 * CCMP replay protection, which the firmware leaves to the driver: the packet number of a decrypted frame
 * has to be above the last one of its key and priority. The parts of an A-MSDU share it. Frame still has
 * its CCMP header.
 */
static
BOOLEAN
IwlRxNewPn(IWL_DEVICE *Dev, const UCHAR *Frame)
{
    BOOLEAN Qos = (Frame[0] & 0xFC) == IWL_FC_QOS_DATA;
    const UCHAR *Ccmp = Frame + IWL_HDR_SIZE_NONQOS + (Qos ? 2 : 0);
    ULONG Key = (Frame[4] & 1) ? Ccmp[3] >> 6 : IWL_RX_PN_PAIRWISE;
    ULONGLONG *Last = &Dev->RxPn[Key][Qos ? Frame[24] & 0x0F : IWL_RX_PN_PRIORITIES - 1];
    ULONGLONG Pn = Ccmp[0] | (ULONG)Ccmp[1] << 8 | (ULONGLONG)IwlGet32(Ccmp + 4) << 16;

    Pn = Pn << 8 | Dev->RxAmsduPart;
    if (Pn <= *Last)
        return FALSE;
    *Last = Pn;
    return TRUE;
}

static
VOID
IwlIndicateFrame(IWL_DEVICE *Dev, const UCHAR *Frame, ULONG Length, ULONG Status)
{
    PUCHAR Buffer;
    PNET_BUFFER_LIST Nbl = NULL;
    PMDL Mdl = NULL;
    ULONG OutLength, Verdict;

    if (Dev->MlmeState != IWL_MLME_CONNECTED)
        return;

    Buffer = ExAllocatePoolWithTag(NonPagedPool, Length, IWL_TAG);
    if (!Buffer)
    {
        InterlockedIncrement(&Dev->RxData[IWL_RX_DATA_NO_NBL]);
        return;
    }
    Verdict = IwlBuildDataRx(Buffer, Frame, Length, Status, Dev->MacAddress, Dev->ConnBssid, Dev->ConnSecure, &OutLength);
    if (Verdict == IWL_RX_DATA_OK && (Frame[1] & 0x40) && !IwlRxNewPn(Dev, Frame))
        Verdict = IWL_RX_DATA_REPLAY;
    if (Verdict == IWL_RX_DATA_OK)
    {
        Mdl = NdisAllocateMdl(Dev->AdapterHandle, Buffer, OutLength);
        if (Mdl)
            Nbl = NdisAllocateNetBufferAndNetBufferList(Dev->RxNblPool, sizeof(IWL_RX_NBL_CONTEXT), 0, Mdl, 0, OutLength);
        if (!Nbl)
            Verdict = IWL_RX_DATA_NO_NBL;
    }
    InterlockedIncrement(&Dev->RxData[Verdict]);
    if (!Nbl)
    {
        if (Mdl)
            NdisFreeMdl(Mdl);
        ExFreePoolWithTag(Buffer, IWL_TAG);
        return;
    }

    InterlockedExchangeAdd64(&Dev->RxBytes, OutLength);
    ((IWL_RX_NBL_CONTEXT *)NET_BUFFER_LIST_CONTEXT_DATA_START(Nbl))->Buffer = Buffer;
    ((IWL_RX_NBL_CONTEXT *)NET_BUFFER_LIST_CONTEXT_DATA_START(Nbl))->Mdl = Mdl;
    IwlHold(Dev);
    NdisMIndicateReceiveNetBufferLists(Dev->AdapterHandle, Nbl, NDIS_DEFAULT_PORT_NUMBER, 1, NDIS_RECEIVE_FLAGS_DISPATCH_LEVEL);
}

VOID
IwlIndicateData(IWL_DEVICE *Dev, const UCHAR *Frame, ULONG Length, ULONG Status)
{
    IwlHold(Dev);
    if (Dev->PauseState == IWL_PAUSE_RUNNING)
        IwlIndicateFrame(Dev, Frame, Length, Status);
    IwlRelease(Dev);
}

VOID
IwlFreeRxNbl(IWL_DEVICE *Dev, PNET_BUFFER_LIST Nbl)
{
    IWL_RX_NBL_CONTEXT Context = *(IWL_RX_NBL_CONTEXT *)NET_BUFFER_LIST_CONTEXT_DATA_START(Nbl);

    NdisFreeNetBufferList(Nbl);
    NdisFreeMdl(Context.Mdl);
    ExFreePoolWithTag(Context.Buffer, IWL_TAG);
    IwlRelease(Dev);
}

/*
 * nwifi's data frame (EAPOL included) to the AP. It goes straight to the Tx ring from the caller's
 * thread; a command in flight makes IwlTxFrame's register access unsafe, so the frame is refused then
 * (RESOURCES, and the sender backs off). A full ring is RESOURCES too.
 */
NDIS_STATUS
IwlTxData(IWL_DEVICE *Dev, PNET_BUFFER_LIST Nbl, const UCHAR *Frame, ULONG Length)
{
    PDOT11_EXTSTA_SEND_CONTEXT Context = NET_BUFFER_LIST_INFO(Nbl, MediaSpecificInformation);
    BOOLEAN Protect, Eapol, Exempt;
    NDIS_STATUS Status;

    if (Dev->MlmeState != IWL_MLME_CONNECTED)
        return NDIS_STATUS_INVALID_STATE;
    if (!IwlDataTxOk(Frame, Length, Dev->MacAddress, Dev->ConnBssid))
        return NDIS_STATUS_NOT_SUPPORTED;
    Eapol = RtlEqualMemory(Frame + IWL_HDR_SIZE_NONQOS, IwlEapolSnap, sizeof(IwlEapolSnap));
    Exempt = Context && Context->usExemptionActionType == DOT11_EXEMPT_ALWAYS;
    if (!IwlDataTxProtect(Eapol, Exempt, Dev->ConnSecure, Dev->PairwiseKey != 0, &Protect))
        return NDIS_STATUS_INVALID_STATE;
    if (Dev->Tx.CmdPending)
        return NDIS_STATUS_RESOURCES;
    Status = IwlTxFrame(Dev, Frame, Length, IWL_AP_STA_ID, Dev->ConnChannel > 14, Protect, Dev->LqValid && !Eapol);
    if (Status == NDIS_STATUS_SUCCESS)
    {
        InterlockedIncrement(&Dev->TxOk);
        InterlockedExchangeAdd64(&Dev->TxBytes, Length);
    }
    else
        InterlockedIncrement(&Dev->TxError);
    return Status;
}

/*
 * While connected, the frames the AP sends the MLME: a deauthentication or disassociation ends the
 * connection.
 */
static
VOID
IwlProcessPeerFrames(IWL_DEVICE *Dev)
{
    UCHAR Frame[IWL_MLME_FRAME_MAX];
    ULONG Length, Reason;
    DOT11_DISASSOCIATION_PARAMETERS Params;

    while ((Length = IwlMlmeGetFrame(Dev, Frame)) != 0)
    {
        if (!IwlParseLeave(Frame, Length, Dev->ConnBssid, &Reason))
            continue;

        RtlZeroMemory(&Params, sizeof(Params));
        Params.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
        Params.Header.Revision = DOT11_DISASSOCIATION_PARAMETERS_REVISION_1;
        Params.Header.Size = sizeof(Params);
        RtlCopyMemory(Params.MacAddr, Dev->ConnBssid, 6);
        Params.uReason = ((Frame[0] & 0xFC) == IWL_FC_DEAUTH ? DOT11_DISASSOC_REASON_PEER_DEAUTHENTICATED :
                                                               DOT11_DISASSOC_REASON_PEER_DISASSOCIATED) | Reason;
        IwlLeave(Dev, FALSE);
        IwlIndicate(Dev, NDIS_STATUS_DOT11_DISASSOCIATION, &Params, sizeof(Params));
        return;
    }
}

/*
 * Runs on the scan thread after each wake-up: connect request (it replaces an old connection, and a
 * disconnect request that came after it cancels it inside IwlConnect; the connect OID clears an
 * older disconnect request), disconnect request, then the AP's own deauthentication.
 */
VOID
IwlMlmeProcess(IWL_DEVICE *Dev)
{
    if (InterlockedExchange(&Dev->ConnectQueued, 0))
    {
        if (Dev->MlmeState == IWL_MLME_CONNECTED)
            IwlLeave(Dev, TRUE);
        InterlockedExchange(&Dev->MlmeState, IWL_MLME_CONNECTING);
        IwlConnect(Dev);
    }

    if (InterlockedExchange(&Dev->DisconnectQueued, 0) && Dev->MlmeState == IWL_MLME_CONNECTED)
        IwlLeave(Dev, TRUE);

    if (InterlockedExchange(&Dev->KeyPending, 0))
    {
        Dev->KeyStatus = Dev->MlmeState == IWL_MLME_CONNECTED ? IwlSetStaKey(Dev, &Dev->KeyRequest) : NDIS_STATUS_INVALID_STATE;
        if (Dev->KeyStatus == NDIS_STATUS_SUCCESS)
        {
            ULONG Slot = Dev->KeyRequest.Group ? Dev->KeyRequest.KeyId : IWL_RX_PN_PAIRWISE, i;

            /* Only now: the frames of the old key arrived before the firmware's answer */
            for (i = 0; i < IWL_RX_PN_PRIORITIES; i++)
                Dev->RxPn[Slot][i] = Dev->KeyRequest.Group ? Dev->KeyRequest.Rsc << 8 | 0xFF : 0;
            if (!Dev->KeyRequest.Group)
            {
                NdisAcquireSpinLock(&Dev->Tx.BssLock);
                RtlCopyMemory(Dev->PtkKey, Dev->KeyRequest.Key, sizeof(Dev->PtkKey));
                Dev->PtkPn = 0;
                InterlockedExchange(&Dev->PairwiseKey, 1);
                NdisReleaseSpinLock(&Dev->Tx.BssLock);
            }
        }
        KeSetEvent(&Dev->KeyDone, IO_NETWORK_INCREMENT, FALSE);
    }

    if (Dev->MlmeState == IWL_MLME_CONNECTED)
        IwlProcessPeerFrames(Dev);
}

/*
 * The key OIDs, called by nwifi after the 4-way handshake. The firmware command goes out on the scan
 * thread (IwlSendCommand has no lock), so the key is handed over and the OID waits for the answer;
 * one key at a time. If the thread has not taken the request after 5 s the request is withdrawn.
 */
NDIS_STATUS
IwlSetKey(IWL_DEVICE *Dev, NDIS_OID Oid, PVOID Buffer, ULONG Length)
{
    IWL_KEY_REQUEST Req;
    LARGE_INTEGER Timeout;
    NDIS_STATUS Status = IwlDecodeKey(Oid, Buffer, Length, Dev->ConnBssid, &Req);

    if (Status != NDIS_STATUS_SUCCESS || !Req.Send)
    {
        RtlSecureZeroMemory(&Req, sizeof(Req));
        return Status;
    }
    if (Dev->MlmeState != IWL_MLME_CONNECTED)
    {
        RtlSecureZeroMemory(&Req, sizeof(Req));
        return NDIS_STATUS_INVALID_STATE;
    }
    if (InterlockedCompareExchange(&Dev->KeyBusy, 1, 0))
    {
        RtlSecureZeroMemory(&Req, sizeof(Req));
        return NDIS_STATUS_RESOURCES;
    }

    Dev->KeyRequest = Req;
    RtlSecureZeroMemory(&Req, sizeof(Req));
    InterlockedExchange(&Dev->KeyPending, 1);
    KeSetEvent(&Dev->ScanEvent, IO_NETWORK_INCREMENT, FALSE);

    Timeout.QuadPart = -5 * 10000000LL;
    if (KeWaitForSingleObject(&Dev->KeyDone, Executive, KernelMode, FALSE, &Timeout) == STATUS_TIMEOUT)
    {
        if (InterlockedExchange(&Dev->KeyPending, 0))
            Dev->KeyStatus = NDIS_STATUS_FAILURE;
        else
            KeWaitForSingleObject(&Dev->KeyDone, Executive, KernelMode, FALSE, NULL);
    }
    Status = Dev->KeyStatus;
    RtlSecureZeroMemory(&Dev->KeyRequest, sizeof(Dev->KeyRequest));
    InterlockedExchange(&Dev->KeyBusy, 0);
    return Status;
}
