/*
 * PROJECT:     LiberNT Intel Wireless 7000 Series Native 802.11 Miniport
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     NDIS general attributes and OID handling for scan-only Native 802.11 (ExtSTA) operation,
 *              shaped like the rtw8852bs miniport
 * COPYRIGHT:   Copyright 2026 Erlbon
 */

#include "iwl7000.h"

#define IWL_ADDRESS_LENGTH      6
#define IWL_MTU_SIZE            1500
#define IWL_MAX_80211_FRAME     2346
#define IWL_LINK_SPEED_BPS      54000000ULL

static NDIS_OID IwlSupportedOids[] =
{
    OID_GEN_SUPPORTED_LIST,
    OID_GEN_HARDWARE_STATUS,
    OID_GEN_MEDIA_SUPPORTED,
    OID_GEN_MEDIA_IN_USE,
    OID_GEN_MAXIMUM_FRAME_SIZE,
    OID_GEN_MAXIMUM_TOTAL_SIZE,
    OID_GEN_TRANSMIT_BLOCK_SIZE,
    OID_GEN_RECEIVE_BLOCK_SIZE,
    OID_GEN_TRANSMIT_BUFFER_SPACE,
    OID_GEN_RECEIVE_BUFFER_SPACE,
    OID_GEN_VENDOR_ID,
    OID_GEN_VENDOR_DESCRIPTION,
    OID_GEN_VENDOR_DRIVER_VERSION,
    OID_GEN_DRIVER_VERSION,
    OID_GEN_PHYSICAL_MEDIUM,
    OID_GEN_CURRENT_PACKET_FILTER,
    OID_GEN_CURRENT_LOOKAHEAD,
    OID_GEN_MAXIMUM_LOOKAHEAD,
    OID_GEN_LINK_SPEED,
    OID_GEN_MEDIA_CONNECT_STATUS,
    OID_GEN_LINK_STATE,
    OID_GEN_STATISTICS,
    OID_GEN_MAXIMUM_SEND_PACKETS,
    OID_GEN_MAC_OPTIONS,
    OID_GEN_XMIT_OK,
    OID_GEN_RCV_OK,
    OID_GEN_XMIT_ERROR,
    OID_GEN_RCV_ERROR,
    OID_GEN_RCV_NO_BUFFER,
    OID_DOT11_MPDU_MAX_LENGTH,
    OID_DOT11_OPERATION_MODE_CAPABILITY,
    OID_DOT11_CURRENT_OPERATION_MODE,
    OID_DOT11_CURRENT_PACKET_FILTER,
    OID_DOT11_CURRENT_PHY_TYPE,
    OID_DOT11_SUPPORTED_PHY_TYPES,
    OID_DOT11_EXTSTA_CAPABILITY,
    OID_DOT11_MULTI_DOMAIN_CAPABILITY_IMPLEMENTED,
    OID_DOT11_NIC_POWER_STATE,
    OID_DOT11_HARDWARE_PHY_STATE,
    OID_DOT11_MAC_ADDRESS,
    OID_DOT11_PERMANENT_ADDRESS,
    OID_DOT11_CURRENT_ADDRESS,
    OID_DOT11_OPERATIONAL_RATE_SET,
    OID_DOT11_RTS_THRESHOLD,
    OID_DOT11_FRAGMENTATION_THRESHOLD,
    OID_DOT11_SCAN_REQUEST,
    OID_DOT11_ENUM_BSS_LIST,
    OID_DOT11_FLUSH_BSS_LIST,
    OID_DOT11_DESIRED_BSS_TYPE,
    OID_DOT11_DESIRED_SSID_LIST,
    OID_DOT11_DESIRED_BSSID_LIST,
    OID_DOT11_ENABLED_AUTHENTICATION_ALGORITHM,
    OID_DOT11_ENABLED_UNICAST_CIPHER_ALGORITHM,
    OID_DOT11_ENABLED_MULTICAST_CIPHER_ALGORITHM,
    OID_DOT11_PRIVACY_EXEMPTION_LIST,
    OID_DOT11_CIPHER_KEY_MAPPING_KEY,
    OID_DOT11_CIPHER_DEFAULT_KEY,
    OID_DOT11_CIPHER_DEFAULT_KEY_ID,
    OID_DOT11_SUPPORTED_UNICAST_ALGORITHM_PAIR,
    OID_DOT11_CONNECT_REQUEST,
    OID_DOT11_DISCONNECT_REQUEST,
};

static
ULONG
IwlChannelToFrequency(ULONG Channel)
{
    if (Channel == 14)
        return 2484;
    if (Channel < 14)
        return 2407 + Channel * 5;
    return 5000 + Channel * 5;
}

/* DOT11_BYTE_ARRAY of DOT11_BSS_ENTRY records with their raw elements, as rtw8852bs builds it; returns the bytes written, 0 if the buffer is too short */
static
ULONG
IwlBuildBssList(IWL_DEVICE *Dev, PUCHAR Buffer, ULONG BufferLength, PULONG BytesNeeded)
{
    ULONGLONG Now = KeQueryInterruptTime();
    PDOT11_BYTE_ARRAY Array;
    PUCHAR Cursor;
    ULONG Payload = 0, Total, i;

    NdisAcquireSpinLock(&Dev->Lock);
    for (i = 0; i < Dev->BssCount; i++)
    {
        if (Now - Dev->Bss[i].LastSeen <= IWL_BSS_EXPIRY_100NS)
            Payload += FIELD_OFFSET(DOT11_BSS_ENTRY, ucBuffer) + Dev->Bss[i].IeLength;
    }

    Total = FIELD_OFFSET(DOT11_BYTE_ARRAY, ucBuffer) + Payload;
    *BytesNeeded = Total;
    if (!Buffer || BufferLength < Total)
    {
        NdisReleaseSpinLock(&Dev->Lock);
        return 0;
    }

    Array = (PDOT11_BYTE_ARRAY)Buffer;
    Array->Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    Array->Header.Revision = DOT11_BSS_ENTRY_BYTE_ARRAY_REVISION_1;
    Array->Header.Size = sizeof(DOT11_BYTE_ARRAY);
    Array->uNumOfBytes = Payload;
    Array->uTotalNumOfBytes = Payload;

    Cursor = Array->ucBuffer;
    for (i = 0; i < Dev->BssCount; i++)
    {
        IWL_BSS *Bss = &Dev->Bss[i];
        PDOT11_BSS_ENTRY Entry = (PDOT11_BSS_ENTRY)Cursor;

        if (Now - Bss->LastSeen > IWL_BSS_EXPIRY_100NS)
            continue;

        RtlZeroMemory(Entry, FIELD_OFFSET(DOT11_BSS_ENTRY, ucBuffer));
        Entry->PhySpecificInfo.uChCenterFrequency = IwlChannelToFrequency(Bss->Channel);
        RtlCopyMemory(Entry->dot11BSSID, Bss->Bssid, IWL_ADDRESS_LENGTH);
        Entry->dot11BSSType = (Bss->Capability & 0x0002) ? dot11_BSS_type_independent : dot11_BSS_type_infrastructure;
        Entry->lRSSI = Bss->Rssi;
        Entry->uLinkQuality = Bss->Rssi >= -50 ? 100 : Bss->Rssi <= -100 ? 0 : (ULONG)(2 * (Bss->Rssi + 100));
        Entry->bInRegDomain = TRUE;
        Entry->usBeaconPeriod = Bss->BeaconPeriod ? Bss->BeaconPeriod : 100;
        Entry->ullTimestamp = Bss->Timestamp;
        Entry->ullHostTimestamp = Bss->LastSeen;
        Entry->usCapabilityInformation = Bss->Capability;
        Entry->uBufferLength = Bss->IeLength;
        RtlCopyMemory(Entry->ucBuffer, Bss->Ies, Bss->IeLength);
        Cursor += FIELD_OFFSET(DOT11_BSS_ENTRY, ucBuffer) + Bss->IeLength;
    }
    NdisReleaseSpinLock(&Dev->Lock);
    return Total;
}

/*
 * Takes from the request the SSIDs to probe (the first IWL_SCAN_MAX_SSIDS; none means one wildcard)
 * and whether it is a passive scan. The SSID list is read from the offset in the request, or from
 * ucBuffer when the offset is 0, which is how nwifi lays it out. The BSS type, BSSID and the
 * request IEs are ignored: every scan is a broadcast-BSSID infrastructure scan.
 */
static
NDIS_STATUS
IwlSetScanRequest(IWL_DEVICE *Dev, PVOID Buffer, ULONG Length)
{
    PDOT11_SCAN_REQUEST_V2 Request = Buffer;
    IWL_SCAN_PARAMS Params = {0};
    ULONG Offset, Count, i;

    if (Length < FIELD_OFFSET(DOT11_SCAN_REQUEST_V2, ucBuffer))
        return NDIS_STATUS_INVALID_LENGTH;
    if (!Dev->RadioOn)
        return NDIS_STATUS_DOT11_POWER_STATE_INVALID;

    Params.Passive = ((ULONG)Request->dot11ScanType & ~(ULONG)dot11_scan_type_forced) == dot11_scan_type_passive;
    Offset = Request->udot11SSIDsOffset ? Request->udot11SSIDsOffset : FIELD_OFFSET(DOT11_SCAN_REQUEST_V2, ucBuffer);
    Count = min(Request->uNumOfdot11SSIDs, IWL_SCAN_MAX_SSIDS);
    if (Count && (Offset > Length || Count * sizeof(DOT11_SSID) > Length - Offset))
        return NDIS_STATUS_INVALID_DATA;

    for (i = 0; i < Count; i++)
    {
        PDOT11_SSID Ssid = (PDOT11_SSID)((PUCHAR)Buffer + Offset) + i;

        if (Ssid->uSSIDLength > IWL_MAX_SSID_LENGTH)
            return NDIS_STATUS_INVALID_DATA;
        Params.SsidLength[i] = Ssid->uSSIDLength;
        RtlCopyMemory(Params.Ssid[i], Ssid->ucSSID, Ssid->uSSIDLength);
    }
    Params.NumSsids = Count ? Count : 1;

    IwlQueueScan(Dev, &Params);
    return NDIS_STATUS_SUCCESS;
}

/*
 * The desired-network OIDs nwifi sets before OID_DOT11_CONNECT_REQUEST. Each list has one entry (an
 * empty SSID list or an SSID of length 0 is "any", the broadcast BSSID is "any"); only the first is
 * taken. A BSS type other than infrastructure, an authentication algorithm other than open or
 * WPA2-PSK, and ciphers other than none or CCMP are refused (decision 3: no TKIP, no WPA3).
 */
static
NDIS_STATUS
IwlSetDesiredNetwork(IWL_DEVICE *Dev, NDIS_OID Oid, PVOID Buffer, ULONG Length)
{
    switch (Oid)
    {
        case OID_DOT11_DESIRED_BSS_TYPE:
            if (Length < sizeof(ULONG))
                return NDIS_STATUS_INVALID_LENGTH;
            return *(PULONG)Buffer == dot11_BSS_type_independent ? NDIS_STATUS_NOT_SUPPORTED : NDIS_STATUS_SUCCESS;

        case OID_DOT11_DESIRED_SSID_LIST:
        {
            PDOT11_SSID_LIST List = Buffer;

            if (Length < FIELD_OFFSET(DOT11_SSID_LIST, SSIDs))
                return NDIS_STATUS_INVALID_LENGTH;
            if (List->uNumOfEntries && Length < FIELD_OFFSET(DOT11_SSID_LIST, SSIDs) + sizeof(DOT11_SSID))
                return NDIS_STATUS_INVALID_LENGTH;
            if (List->uNumOfEntries && List->SSIDs[0].uSSIDLength > IWL_MAX_SSID_LENGTH)
                return NDIS_STATUS_INVALID_DATA;

            NdisAcquireSpinLock(&Dev->Lock);
            Dev->DesiredSsidLength = List->uNumOfEntries ? List->SSIDs[0].uSSIDLength : 0;
            RtlCopyMemory(Dev->DesiredSsid, List->SSIDs[0].ucSSID, Dev->DesiredSsidLength);
            NdisReleaseSpinLock(&Dev->Lock);
            return NDIS_STATUS_SUCCESS;
        }

        case OID_DOT11_DESIRED_BSSID_LIST:
        {
            PDOT11_BSSID_LIST List = Buffer;
            static const UCHAR Broadcast[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

            if (Length < FIELD_OFFSET(DOT11_BSSID_LIST, BSSIDs))
                return NDIS_STATUS_INVALID_LENGTH;
            if (List->uNumOfEntries && Length < FIELD_OFFSET(DOT11_BSSID_LIST, BSSIDs) + 6)
                return NDIS_STATUS_INVALID_LENGTH;

            NdisAcquireSpinLock(&Dev->Lock);
            Dev->HaveDesiredBssid = List->uNumOfEntries && !RtlEqualMemory(List->BSSIDs[0], Broadcast, 6);
            if (Dev->HaveDesiredBssid)
                RtlCopyMemory(Dev->DesiredBssid, List->BSSIDs[0], 6);
            NdisReleaseSpinLock(&Dev->Lock);
            return NDIS_STATUS_SUCCESS;
        }

        case OID_DOT11_ENABLED_AUTHENTICATION_ALGORITHM:
        {
            PDOT11_AUTH_ALGORITHM_LIST List = Buffer;

            if (Length < FIELD_OFFSET(DOT11_AUTH_ALGORITHM_LIST, AlgorithmIds) + sizeof(ULONG) || !List->uNumOfEntries)
                return NDIS_STATUS_INVALID_LENGTH;
            if (List->AlgorithmIds[0] != DOT11_AUTH_ALGO_80211_OPEN && List->AlgorithmIds[0] != DOT11_AUTH_ALGO_RSNA_PSK)
                return NDIS_STATUS_NOT_SUPPORTED;
            Dev->AuthAlgorithm = List->AlgorithmIds[0];
            return NDIS_STATUS_SUCCESS;
        }

        case OID_DOT11_ENABLED_UNICAST_CIPHER_ALGORITHM:
        case OID_DOT11_ENABLED_MULTICAST_CIPHER_ALGORITHM:
        {
            PDOT11_CIPHER_ALGORITHM_LIST List = Buffer;

            if (Length < FIELD_OFFSET(DOT11_CIPHER_ALGORITHM_LIST, AlgorithmIds) + sizeof(ULONG) || !List->uNumOfEntries)
                return NDIS_STATUS_INVALID_LENGTH;
            if (List->AlgorithmIds[0] != DOT11_CIPHER_ALGO_NONE && List->AlgorithmIds[0] != DOT11_CIPHER_ALGO_CCMP)
                return NDIS_STATUS_NOT_SUPPORTED;
            if (Oid == OID_DOT11_ENABLED_UNICAST_CIPHER_ALGORITHM)
                Dev->UnicastCipher = List->AlgorithmIds[0];
            else
                Dev->MulticastCipher = List->AlgorithmIds[0];
            return NDIS_STATUS_SUCCESS;
        }
    }
    return NDIS_STATUS_NOT_SUPPORTED;
}

/* The key of a DOT11_KEY_ALGO_CCMP: usKeyLength covers its header and the 16 key bytes. Read bytewise: in a default key it starts at offset 22 of the OID buffer, not 4-aligned. */
static
NDIS_STATUS
IwlDecodeCcmpKey(const UCHAR *Encoded, ULONG KeyLength, ULONG Available, IWL_KEY_REQUEST *Req)
{
    ULONGLONG Little = 0, Big = 0;
    ULONG i;

    if (KeyLength != FIELD_OFFSET(DOT11_KEY_ALGO_CCMP, ucCCMPKey) + sizeof(Req->Key) || KeyLength > Available ||
        IwlGet32(Encoded + FIELD_OFFSET(DOT11_KEY_ALGO_CCMP, ulCCMPKeyLength)) != sizeof(Req->Key))
        return NDIS_STATUS_INVALID_LENGTH;
    /* The byte order of ucIV48Counter is not documented: the smaller reading is never above the real number */
    for (i = 0; i < sizeof(((DOT11_KEY_ALGO_CCMP *)NULL)->ucIV48Counter); i++)
    {
        Little |= (ULONGLONG)Encoded[i] << (8 * i);
        Big = Big << 8 | Encoded[i];
    }
    Req->Rsc = min(Little, Big);
    RtlCopyMemory(Req->Key, Encoded + FIELD_OFFSET(DOT11_KEY_ALGO_CCMP, ucCCMPKey), sizeof(Req->Key));
    Req->Send = TRUE;
    return NDIS_STATUS_SUCCESS;
}

/*
 * OID_DOT11_CIPHER_KEY_MAPPING_KEY (a DOT11_BYTE_ARRAY around a DOT11_CIPHER_KEY_MAPPING_KEY_VALUE,
 * the pairwise key; only the AP, Bssid, is a peer) and OID_DOT11_CIPHER_DEFAULT_KEY (the group key,
 * index 0 to 3). Only CCMP keys are sent to the firmware (decision 3); Send stays FALSE for a delete
 * (Linux sends nothing either) and for the key with algorithm NONE that nwifi sets to hand the
 * firmware its credential (OID_DOT11_CIPHER_DEFAULT_KEY index 0, ignored). Direction and the static
 * flag are not used.
 */
NDIS_STATUS
IwlDecodeKey(NDIS_OID Oid, PVOID Buffer, ULONG Length, const UCHAR *Bssid, IWL_KEY_REQUEST *Req)
{
    RtlZeroMemory(Req, sizeof(*Req));

    if (Oid == OID_DOT11_CIPHER_KEY_MAPPING_KEY)
    {
        PDOT11_BYTE_ARRAY Array = Buffer;
        PDOT11_CIPHER_KEY_MAPPING_KEY_VALUE Value;
        ULONG KeyOffset = FIELD_OFFSET(DOT11_CIPHER_KEY_MAPPING_KEY_VALUE, ucKey);

        if (Length < FIELD_OFFSET(DOT11_BYTE_ARRAY, ucBuffer) ||
            Array->uNumOfBytes < KeyOffset || Array->uNumOfBytes > Length - FIELD_OFFSET(DOT11_BYTE_ARRAY, ucBuffer))
            return NDIS_STATUS_INVALID_LENGTH;
        Value = (PDOT11_CIPHER_KEY_MAPPING_KEY_VALUE)Array->ucBuffer;
        if (Value->bDelete)
            return NDIS_STATUS_SUCCESS;
        if (Value->AlgorithmId != DOT11_CIPHER_ALGO_CCMP)
            return NDIS_STATUS_NOT_SUPPORTED;
        if (!RtlEqualMemory(Value->PeerMacAddr, Bssid, 6))
            return NDIS_STATUS_INVALID_DATA;
        return IwlDecodeCcmpKey(Value->ucKey, Value->usKeyLength, Array->uNumOfBytes - KeyOffset, Req);
    }

    if (Oid == OID_DOT11_CIPHER_DEFAULT_KEY)
    {
        PDOT11_CIPHER_DEFAULT_KEY_VALUE Value = Buffer;
        ULONG KeyOffset = FIELD_OFFSET(DOT11_CIPHER_DEFAULT_KEY_VALUE, ucKey);
        NDIS_STATUS Status;

        if (Length < KeyOffset)
            return NDIS_STATUS_INVALID_LENGTH;
        if (Value->bDelete || Value->AlgorithmId == DOT11_CIPHER_ALGO_NONE)
            return NDIS_STATUS_SUCCESS;
        if (Value->AlgorithmId != DOT11_CIPHER_ALGO_CCMP || Value->uKeyIndex > 3)
            return NDIS_STATUS_NOT_SUPPORTED;
        Status = IwlDecodeCcmpKey(Value->ucKey, Value->usKeyLength, Length - KeyOffset, Req);
        Req->Group = TRUE;
        Req->KeyId = (UCHAR)Value->uKeyIndex;
        return Status;
    }

    return NDIS_STATUS_NOT_SUPPORTED;
}

/*
 * The counts OID_GEN_RCV_OK, _RCV_ERROR and _RCV_NO_BUFFER report, from the data frame verdicts of
 * IwlBuildDataRx: frames that are not for us are no error; frames we cannot deliver (fragments,
 * A-MSDU, HT control, a bad MIC, clear data on a secured link, short ones) are.
 */
VOID
IwlRxCounters(const volatile LONG *RxData, PULONG Ok, PULONG Errors, PULONG NoBuffer)
{
    ULONG Kind;

    *Ok = RxData[IWL_RX_DATA_OK];
    *NoBuffer = RxData[IWL_RX_DATA_NO_NBL];
    *Errors = 0;
    for (Kind = 0; Kind < IWL_RX_DATA_KINDS; Kind++)
    {
        if (Kind != IWL_RX_DATA_OK && Kind != IWL_RX_DATA_IGNORED && Kind != IWL_RX_DATA_NO_NBL)
            *Errors += RxData[Kind];
    }
}

/* DOT11_LINK_QUALITY_ENTRY quality, 0 to 100, from the signal in dBm: the 2 * (RSSI + 100) nwifi inverts */
UCHAR
IwlLinkQuality(LONG Rssi)
{
    LONG Quality = 2 * (Rssi + 100);

    return (UCHAR)(Quality < 0 ? 0 : Quality > 100 ? 100 : Quality);
}

NDIS_STATUS
IwlSetGeneralAttributes(IWL_DEVICE *Dev)
{
    NDIS_MINIPORT_ADAPTER_GENERAL_ATTRIBUTES General;

    RtlZeroMemory(&General, sizeof(General));
    General.Header.Type = NDIS_OBJECT_TYPE_MINIPORT_ADAPTER_GENERAL_ATTRIBUTES;
    General.Header.Revision = NDIS_MINIPORT_ADAPTER_GENERAL_ATTRIBUTES_REVISION_1;
    General.Header.Size = sizeof(General);
    General.MediaType = NdisMediumNative802_11;
    General.PhysicalMediumType = NdisPhysicalMediumNative802_11;
    General.MtuSize = IWL_MTU_SIZE;
    General.MaxXmitLinkSpeed = IWL_LINK_SPEED_BPS;
    General.MaxRcvLinkSpeed = IWL_LINK_SPEED_BPS;
    General.XmitLinkSpeed = NDIS_LINK_SPEED_UNKNOWN;
    General.RcvLinkSpeed = NDIS_LINK_SPEED_UNKNOWN;
    General.MediaConnectState = MediaConnectStateDisconnected;
    General.MediaDuplexState = MediaDuplexStateFull;
    General.LookaheadSize = IWL_MAX_80211_FRAME;
    General.MacOptions = NDIS_MAC_OPTION_COPY_LOOKAHEAD_DATA | NDIS_MAC_OPTION_TRANSFERS_NOT_PEND |
                         NDIS_MAC_OPTION_NO_LOOPBACK;
    General.SupportedPacketFilters = NDIS_PACKET_TYPE_DIRECTED | NDIS_PACKET_TYPE_MULTICAST |
                                     NDIS_PACKET_TYPE_ALL_MULTICAST | NDIS_PACKET_TYPE_BROADCAST;
    General.MaxMulticastListSize = 32;
    General.MacAddressLength = IWL_ADDRESS_LENGTH;
    RtlCopyMemory(General.PermanentMacAddress, Dev->MacAddress, IWL_ADDRESS_LENGTH);
    RtlCopyMemory(General.CurrentMacAddress, Dev->MacAddress, IWL_ADDRESS_LENGTH);
    General.AccessType = NET_IF_ACCESS_BROADCAST;
    General.DirectionType = NET_IF_DIRECTION_SENDRECEIVE;
    General.ConnectionType = NET_IF_CONNECTION_DEDICATED;
    General.IfType = IF_TYPE_IEEE80211;
    General.IfConnectorPresent = TRUE;
    General.SupportedOidList = IwlSupportedOids;
    General.SupportedOidListLength = sizeof(IwlSupportedOids);

    return NdisMSetMiniportAttributes(Dev->AdapterHandle, (PNDIS_MINIPORT_ADAPTER_ATTRIBUTES)&General);
}

/* NDIS_LINK_STATE for OID_GEN_LINK_STATE and the NDIS_STATUS_LINK_STATE indication; LinkSpeed is in units of 100 bps */
VOID
IwlFillLinkState(PNDIS_LINK_STATE State, BOOLEAN Connected, ULONG LinkSpeed)
{
    RtlZeroMemory(State, sizeof(*State));
    State->Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    State->Header.Revision = NDIS_LINK_STATE_REVISION_1;
    State->Header.Size = sizeof(*State);
    State->MediaConnectState = Connected ? MediaConnectStateConnected : MediaConnectStateDisconnected;
    State->MediaDuplexState = MediaDuplexStateFull;
    State->XmitLinkSpeed = Connected ? (ULONG64)LinkSpeed * 100 : NDIS_LINK_SPEED_UNKNOWN;
    State->RcvLinkSpeed = State->XmitLinkSpeed;
    State->PauseFunctions = NdisPauseFunctionsUnsupported;
}

static
NDIS_STATUS
IwlQueryBuffer(PNDIS_OID_REQUEST Request, const VOID *Data, ULONG Length)
{
    if (Request->DATA.QUERY_INFORMATION.InformationBufferLength < Length)
    {
        Request->DATA.QUERY_INFORMATION.BytesNeeded = Length;
        return NDIS_STATUS_BUFFER_TOO_SHORT;
    }

    RtlCopyMemory(Request->DATA.QUERY_INFORMATION.InformationBuffer, Data, Length);
    Request->DATA.QUERY_INFORMATION.BytesWritten = Length;
    return NDIS_STATUS_SUCCESS;
}

static
NDIS_STATUS
IwlQueryUlong(PNDIS_OID_REQUEST Request, ULONG Value)
{
    return IwlQueryBuffer(Request, &Value, sizeof(Value));
}

static
NDIS_STATUS
IwlOidQueryDot11(IWL_DEVICE *Dev, PNDIS_OID_REQUEST Request)
{
    switch (Request->DATA.QUERY_INFORMATION.Oid)
    {
        case OID_DOT11_MPDU_MAX_LENGTH:
            return IwlQueryUlong(Request, IWL_MAX_80211_FRAME);

        case OID_DOT11_OPERATION_MODE_CAPABILITY:
        {
            DOT11_OPERATION_MODE_CAPABILITY Capability;

            RtlZeroMemory(&Capability, sizeof(Capability));
            Capability.uMajorVersion = 2;
            Capability.uNumOfTXBuffers = 1;
            Capability.uNumOfRXBuffers = 1;
            Capability.uOpModeCapability = DOT11_OPERATION_MODE_EXTENSIBLE_STATION;
            return IwlQueryBuffer(Request, &Capability, sizeof(Capability));
        }

        case OID_DOT11_CURRENT_OPERATION_MODE:
        {
            DOT11_CURRENT_OPERATION_MODE Mode;

            RtlZeroMemory(&Mode, sizeof(Mode));
            Mode.uCurrentOpMode = DOT11_OPERATION_MODE_EXTENSIBLE_STATION;
            return IwlQueryBuffer(Request, &Mode, sizeof(Mode));
        }

        case OID_DOT11_CURRENT_PHY_TYPE:
            return IwlQueryUlong(Request, dot11_phy_type_erp);

        case OID_DOT11_SUPPORTED_PHY_TYPES:
        {
            /* the payload is DOT11_SUPPORTED_PHY_TYPES, which has no NDIS header (as nwifi reads it) */
            ULONG Buffer[4];
            PDOT11_SUPPORTED_PHY_TYPES Types = (PDOT11_SUPPORTED_PHY_TYPES)Buffer;

            Types->uNumOfEntries = 2;
            Types->uTotalNumOfEntries = 2;
            Types->dot11PHYType[0] = dot11_phy_type_erp;
            Types->dot11PHYType[1] = dot11_phy_type_ofdm;
            return IwlQueryBuffer(Request, Buffer, sizeof(Buffer));
        }

        case OID_DOT11_EXTSTA_CAPABILITY:
        {
            DOT11_EXTSTA_CAPABILITY Capability;

            RtlZeroMemory(&Capability, sizeof(Capability));
            Capability.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
            Capability.Header.Revision = DOT11_EXTSTA_CAPABILITY_REVISION_1;
            Capability.Header.Size = sizeof(Capability);
            Capability.uScanSSIDListSize = 1;
            Capability.uDesiredBSSIDListSize = 1;
            Capability.uDesiredSSIDListSize = 1;
            return IwlQueryBuffer(Request, &Capability, sizeof(Capability));
        }

        case OID_DOT11_MULTI_DOMAIN_CAPABILITY_IMPLEMENTED:
            return IwlQueryUlong(Request, FALSE);

        case OID_DOT11_SUPPORTED_UNICAST_ALGORITHM_PAIR:
        {
            /* open with no cipher, WPA2-PSK with CCMP: the header, two counts and two pairs */
            ULONG Buffer[7] = {0};
            PDOT11_AUTH_CIPHER_PAIR_LIST List = (PDOT11_AUTH_CIPHER_PAIR_LIST)Buffer;

            List->Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
            List->Header.Revision = DOT11_AUTH_CIPHER_PAIR_LIST_REVISION_1;
            List->Header.Size = sizeof(Buffer);
            List->uNumOfEntries = 2;
            List->uTotalNumOfEntries = 2;
            List->AuthCipherPairs[0].AuthAlgoId = DOT11_AUTH_ALGO_80211_OPEN;
            List->AuthCipherPairs[0].CipherAlgoId = DOT11_CIPHER_ALGO_NONE;
            List->AuthCipherPairs[1].AuthAlgoId = DOT11_AUTH_ALGO_RSNA_PSK;
            List->AuthCipherPairs[1].CipherAlgoId = DOT11_CIPHER_ALGO_CCMP;
            return IwlQueryBuffer(Request, Buffer, sizeof(Buffer));
        }

        case OID_DOT11_CURRENT_PACKET_FILTER:
            return IwlQueryUlong(Request, Dev->PacketFilter);

        case OID_DOT11_ENUM_BSS_LIST:
        {
            ULONG Needed;
            ULONG Written = IwlBuildBssList(Dev, Request->DATA.QUERY_INFORMATION.InformationBuffer,
                                            Request->DATA.QUERY_INFORMATION.InformationBufferLength, &Needed);

            Request->DATA.QUERY_INFORMATION.BytesWritten = Written;
            Request->DATA.QUERY_INFORMATION.BytesNeeded = Needed;
            return Written ? NDIS_STATUS_SUCCESS : NDIS_STATUS_BUFFER_TOO_SHORT;
        }

        case OID_DOT11_RTS_THRESHOLD:
            return IwlQueryUlong(Request, 2347);

        case OID_DOT11_FRAGMENTATION_THRESHOLD:
            return IwlQueryUlong(Request, 2346);

        case OID_DOT11_NIC_POWER_STATE:
        case OID_DOT11_HARDWARE_PHY_STATE:
        {
            BOOLEAN On = Dev->RadioOn;
            return IwlQueryBuffer(Request, &On, sizeof(On));
        }

        case OID_DOT11_MAC_ADDRESS:
        case OID_DOT11_CURRENT_ADDRESS:
        case OID_DOT11_PERMANENT_ADDRESS:
            return IwlQueryBuffer(Request, Dev->MacAddress, IWL_ADDRESS_LENGTH);

        case OID_DOT11_OPERATIONAL_RATE_SET:
        {
            static const UCHAR Rates[] = { 2, 4, 11, 22, 12, 18, 24, 36, 48, 72, 96, 108 };
            DOT11_RATE_SET RateSet;

            RtlZeroMemory(&RateSet, sizeof(RateSet));
            RateSet.uRateSetLength = sizeof(Rates);
            RtlCopyMemory(RateSet.ucRateSet, Rates, sizeof(Rates));
            return IwlQueryBuffer(Request, &RateSet, sizeof(RateSet));
        }

        default:
            return NDIS_STATUS_NOT_SUPPORTED;
    }
}

static
NDIS_STATUS
IwlOidQuery(IWL_DEVICE *Dev, PNDIS_OID_REQUEST Request)
{
    switch (Request->DATA.QUERY_INFORMATION.Oid)
    {
        case OID_GEN_SUPPORTED_LIST:
            return IwlQueryBuffer(Request, IwlSupportedOids, sizeof(IwlSupportedOids));

        case OID_GEN_HARDWARE_STATUS:
            return IwlQueryUlong(Request, NdisHardwareStatusReady);

        case OID_GEN_MEDIA_SUPPORTED:
        case OID_GEN_MEDIA_IN_USE:
            return IwlQueryUlong(Request, NdisMediumNative802_11);

        case OID_GEN_PHYSICAL_MEDIUM:
            return IwlQueryUlong(Request, NdisPhysicalMediumNative802_11);

        case OID_GEN_MAXIMUM_FRAME_SIZE:
            return IwlQueryUlong(Request, IWL_MTU_SIZE);

        case OID_GEN_MAXIMUM_TOTAL_SIZE:
        case OID_GEN_TRANSMIT_BLOCK_SIZE:
        case OID_GEN_RECEIVE_BLOCK_SIZE:
        case OID_GEN_CURRENT_LOOKAHEAD:
        case OID_GEN_MAXIMUM_LOOKAHEAD:
            return IwlQueryUlong(Request, IWL_MAX_80211_FRAME);

        case OID_GEN_TRANSMIT_BUFFER_SPACE:
        case OID_GEN_RECEIVE_BUFFER_SPACE:
            return IwlQueryUlong(Request, IWL_MAX_80211_FRAME);

        case OID_GEN_VENDOR_ID:
            return IwlQueryUlong(Request, (Dev->MacAddress[0] << 16) | (Dev->MacAddress[1] << 8) | Dev->MacAddress[2]);

        case OID_GEN_VENDOR_DESCRIPTION:
        {
            static const CHAR Description[] = "Intel Wireless 7265 (iwl7000)";
            return IwlQueryBuffer(Request, Description, sizeof(Description));
        }

        case OID_GEN_VENDOR_DRIVER_VERSION:
            return IwlQueryUlong(Request, 0x00010000);

        case OID_GEN_DRIVER_VERSION:
        {
            USHORT Version = (6 << 8) | 20;
            return IwlQueryBuffer(Request, &Version, sizeof(Version));
        }

        case OID_GEN_CURRENT_PACKET_FILTER:
            return IwlQueryUlong(Request, Dev->PacketFilter);

        case OID_GEN_LINK_SPEED:
            return IwlQueryUlong(Request, Dev->MlmeState == IWL_MLME_CONNECTED ? Dev->LinkSpeed : 0);

        case OID_GEN_MEDIA_CONNECT_STATUS:
            return IwlQueryUlong(Request, Dev->MlmeState == IWL_MLME_CONNECTED ? NdisMediaStateConnected : NdisMediaStateDisconnected);

        case OID_GEN_LINK_STATE:
        {
            NDIS_LINK_STATE State;

            IwlFillLinkState(&State, Dev->MlmeState == IWL_MLME_CONNECTED, Dev->LinkSpeed);
            return IwlQueryBuffer(Request, &State, sizeof(State));
        }

        case OID_GEN_MAXIMUM_SEND_PACKETS:
            return IwlQueryUlong(Request, 1);

        case OID_GEN_MAC_OPTIONS:
            return IwlQueryUlong(Request, NDIS_MAC_OPTION_COPY_LOOKAHEAD_DATA | NDIS_MAC_OPTION_TRANSFERS_NOT_PEND |
                                          NDIS_MAC_OPTION_NO_LOOPBACK);

        case OID_GEN_XMIT_OK:
            return IwlQueryUlong(Request, Dev->TxOk);

        case OID_GEN_XMIT_ERROR:
            return IwlQueryUlong(Request, Dev->TxError);

        case OID_GEN_RCV_OK:
        case OID_GEN_RCV_ERROR:
        case OID_GEN_RCV_NO_BUFFER:
        {
            ULONG Ok, Errors, NoBuffer;
            NDIS_OID Oid = Request->DATA.QUERY_INFORMATION.Oid;

            IwlRxCounters(Dev->RxData, &Ok, &Errors, &NoBuffer);
            return IwlQueryUlong(Request, Oid == OID_GEN_RCV_OK ? Ok : Oid == OID_GEN_RCV_ERROR ? Errors : NoBuffer);
        }

        case OID_GEN_STATISTICS:
        {
            NDIS_STATISTICS_INFO Stats;
            ULONG Ok, Errors, NoBuffer;

            IwlRxCounters(Dev->RxData, &Ok, &Errors, &NoBuffer);
            RtlZeroMemory(&Stats, sizeof(Stats));
            Stats.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
            Stats.Header.Revision = NDIS_STATISTICS_INFO_REVISION_1;
            Stats.Header.Size = sizeof(Stats);
            Stats.SupportedStatistics = NDIS_STATISTICS_FLAGS_VALID_DIRECTED_FRAMES_RCV |
                                        NDIS_STATISTICS_FLAGS_VALID_DIRECTED_FRAMES_XMIT |
                                        NDIS_STATISTICS_FLAGS_VALID_BYTES_RCV |
                                        NDIS_STATISTICS_FLAGS_VALID_BYTES_XMIT |
                                        NDIS_STATISTICS_FLAGS_VALID_RCV_ERROR |
                                        NDIS_STATISTICS_FLAGS_VALID_XMIT_ERROR;
            Stats.ifHCInOctets = Dev->RxBytes;
            Stats.ifHCInUcastPkts = Ok;
            Stats.ifHCOutOctets = Dev->TxBytes;
            Stats.ifHCOutUcastPkts = Dev->TxOk;
            Stats.ifInErrors = Errors;
            Stats.ifOutErrors = Dev->TxError;
            return IwlQueryBuffer(Request, &Stats, sizeof(Stats));
        }

        default:
            return IwlOidQueryDot11(Dev, Request);
    }
}

static
NDIS_STATUS
IwlOidSet(IWL_DEVICE *Dev, PNDIS_OID_REQUEST Request)
{
    PVOID Buffer = Request->DATA.SET_INFORMATION.InformationBuffer;
    ULONG Length = Request->DATA.SET_INFORMATION.InformationBufferLength;

    switch (Request->DATA.SET_INFORMATION.Oid)
    {
        case OID_GEN_CURRENT_PACKET_FILTER:
        case OID_DOT11_CURRENT_PACKET_FILTER:
            if (Length < sizeof(ULONG))
            {
                Request->DATA.SET_INFORMATION.BytesNeeded = sizeof(ULONG);
                return NDIS_STATUS_INVALID_LENGTH;
            }
            Dev->PacketFilter = *(PULONG)Buffer;
            break;

        case OID_GEN_CURRENT_LOOKAHEAD:
            if (Length < sizeof(ULONG))
            {
                Request->DATA.SET_INFORMATION.BytesNeeded = sizeof(ULONG);
                return NDIS_STATUS_INVALID_LENGTH;
            }
            break;

        case OID_DOT11_CURRENT_OPERATION_MODE:
            if (Length < sizeof(DOT11_CURRENT_OPERATION_MODE))
                return NDIS_STATUS_INVALID_LENGTH;
            if (((PDOT11_CURRENT_OPERATION_MODE)Buffer)->uCurrentOpMode != DOT11_OPERATION_MODE_EXTENSIBLE_STATION)
                return NDIS_STATUS_INVALID_DATA;
            break;

        case OID_DOT11_NIC_POWER_STATE:
            if (Length < sizeof(BOOLEAN))
                return NDIS_STATUS_INVALID_LENGTH;
            Dev->RadioOn = *(PBOOLEAN)Buffer;
            break;

        case OID_DOT11_CURRENT_PHY_TYPE:
            if (Length < sizeof(ULONG))
                return NDIS_STATUS_INVALID_LENGTH;
            break;

        case OID_DOT11_SCAN_REQUEST:
        {
            NDIS_STATUS Status = IwlSetScanRequest(Dev, Buffer, Length);

            if (Status != NDIS_STATUS_SUCCESS)
                return Status;
            break;
        }

        case OID_DOT11_FLUSH_BSS_LIST:
            NdisAcquireSpinLock(&Dev->Lock);
            Dev->BssCount = 0;
            NdisReleaseSpinLock(&Dev->Lock);
            break;

        case OID_DOT11_DESIRED_BSS_TYPE:
        case OID_DOT11_DESIRED_SSID_LIST:
        case OID_DOT11_DESIRED_BSSID_LIST:
        case OID_DOT11_ENABLED_AUTHENTICATION_ALGORITHM:
        case OID_DOT11_ENABLED_UNICAST_CIPHER_ALGORITHM:
        case OID_DOT11_ENABLED_MULTICAST_CIPHER_ALGORITHM:
        {
            NDIS_STATUS Status = IwlSetDesiredNetwork(Dev, Request->DATA.SET_INFORMATION.Oid, Buffer, Length);

            if (Status != NDIS_STATUS_SUCCESS)
                return Status;
            break;
        }

        case OID_DOT11_PRIVACY_EXEMPTION_LIST:
            break;

        case OID_DOT11_CIPHER_KEY_MAPPING_KEY:
        case OID_DOT11_CIPHER_DEFAULT_KEY:
            return IwlSetKey(Dev, Request->DATA.SET_INFORMATION.Oid, Buffer, Length);

        case OID_DOT11_CIPHER_DEFAULT_KEY_ID:
            if (Length < sizeof(ULONG))
                return NDIS_STATUS_INVALID_LENGTH;
            if (*(PULONG)Buffer > 3)
                return NDIS_STATUS_INVALID_DATA;
            break;

        case OID_DOT11_CONNECT_REQUEST:
            if (!Dev->RadioOn)
                return NDIS_STATUS_DOT11_POWER_STATE_INVALID;
            InterlockedExchange(&Dev->DisconnectQueued, 0);
            InterlockedExchange(&Dev->ConnectQueued, 1);
            KeSetEvent(&Dev->ScanEvent, IO_NETWORK_INCREMENT, FALSE);
            break;

        case OID_DOT11_DISCONNECT_REQUEST:
            if (Dev->MlmeState == IWL_MLME_IDLE && !Dev->ConnectQueued)
                return NDIS_STATUS_INVALID_STATE;
            InterlockedExchange(&Dev->DisconnectQueued, 1);
            KeSetEvent(&Dev->ScanEvent, IO_NETWORK_INCREMENT, FALSE);
            break;

        case OID_GEN_NETWORK_LAYER_ADDRESSES:
        case OID_PNP_SET_POWER:
        case OID_PNP_ADD_WAKE_UP_PATTERN:
        case OID_PNP_REMOVE_WAKE_UP_PATTERN:
            break;

        default:
            return NDIS_STATUS_NOT_SUPPORTED;
    }

    Request->DATA.SET_INFORMATION.BytesRead = Length;
    return NDIS_STATUS_SUCCESS;
}

/* nwifi reads the BSS list through a method request */
static
NDIS_STATUS
IwlOidMethod(IWL_DEVICE *Dev, PNDIS_OID_REQUEST Request)
{
    switch (Request->DATA.METHOD_INFORMATION.Oid)
    {
        case OID_DOT11_ENUM_BSS_LIST:
        {
            ULONG Needed;
            ULONG Written = IwlBuildBssList(Dev, Request->DATA.METHOD_INFORMATION.InformationBuffer,
                                            Request->DATA.METHOD_INFORMATION.OutputBufferLength, &Needed);

            Request->DATA.METHOD_INFORMATION.BytesWritten = Written;
            Request->DATA.METHOD_INFORMATION.BytesNeeded = Needed;
            return Written ? NDIS_STATUS_SUCCESS : NDIS_STATUS_BUFFER_TOO_SHORT;
        }

        case OID_DOT11_SCAN_REQUEST:
            Request->DATA.METHOD_INFORMATION.BytesWritten = 0;
            return IwlSetScanRequest(Dev, Request->DATA.METHOD_INFORMATION.InformationBuffer,
                                     Request->DATA.METHOD_INFORMATION.InputBufferLength);

        default:
            return NDIS_STATUS_NOT_SUPPORTED;
    }
}

NDIS_STATUS
NTAPI
IwlMiniportOidRequest(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ PNDIS_OID_REQUEST OidRequest)
{
    IWL_DEVICE *Dev = MiniportAdapterContext;

    if (Dev->Removed)
        return NDIS_STATUS_NOT_ACCEPTED;

    switch (OidRequest->RequestType)
    {
        case NdisRequestQueryInformation:
        case NdisRequestQueryStatistics:
            return IwlOidQuery(Dev, OidRequest);

        case NdisRequestSetInformation:
            return IwlOidSet(Dev, OidRequest);

        case NdisRequestMethod:
            return IwlOidMethod(Dev, OidRequest);

        default:
            return NDIS_STATUS_NOT_SUPPORTED;
    }
}

VOID
NTAPI
IwlMiniportCancelOidRequest(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ PVOID RequestId)
{
    UNREFERENCED_PARAMETER(MiniportAdapterContext);
    UNREFERENCED_PARAMETER(RequestId);
}

VOID
IwlHold(IWL_DEVICE *Dev)
{
    InterlockedIncrement(&Dev->Busy);
}

VOID
IwlRelease(IWL_DEVICE *Dev)
{
    LONG Busy = InterlockedDecrement(&Dev->Busy);

    ASSERT(Busy >= 0);
    if (!Busy && InterlockedCompareExchange(&Dev->PauseState, IWL_PAUSE_PAUSED, IWL_PAUSE_PAUSING) == IWL_PAUSE_PAUSING)
        NdisMPauseComplete(Dev->AdapterHandle);
}

NDIS_STATUS
NTAPI
IwlMiniportPause(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ PNDIS_MINIPORT_PAUSE_PARAMETERS PauseParameters)
{
    IWL_DEVICE *Dev = MiniportAdapterContext;
    LONG Previous;

    UNREFERENCED_PARAMETER(PauseParameters);
    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);

    Previous = InterlockedExchange(&Dev->PauseState, IWL_PAUSE_PAUSING);
    ASSERT(Previous == IWL_PAUSE_RUNNING);
    DBG_UNREFERENCED_LOCAL_VARIABLE(Previous);

    /* Unless nothing is held, the last IwlRelease completes the pause */
    if (!Dev->Busy && InterlockedCompareExchange(&Dev->PauseState, IWL_PAUSE_PAUSED, IWL_PAUSE_PAUSING) == IWL_PAUSE_PAUSING)
        return NDIS_STATUS_SUCCESS;
    return NDIS_STATUS_PENDING;
}

NDIS_STATUS
NTAPI
IwlMiniportRestart(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ PNDIS_MINIPORT_RESTART_PARAMETERS RestartParameters)
{
    IWL_DEVICE *Dev = MiniportAdapterContext;
    LONG Previous;

    UNREFERENCED_PARAMETER(RestartParameters);
    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);

    Previous = InterlockedExchange(&Dev->PauseState, IWL_PAUSE_RUNNING);
    ASSERT(Previous != IWL_PAUSE_PAUSING);
    DBG_UNREFERENCED_LOCAL_VARIABLE(Previous);
    return NDIS_STATUS_SUCCESS;
}
