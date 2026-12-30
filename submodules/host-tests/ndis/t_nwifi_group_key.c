/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     WPA2 group keys nwifi gives the miniport: a key in use is not installed again, a new one carries the Key RSC
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "drivers/network/nwifi/supplicant.c"
#include <hostrt.h>
#include <string.h>
#include <rsna_eapol.h>
#include <rsna_hmac.h>
#include <rsna_keywrap.h>
/* The access point's EAPOL-Key frame builder of test_rsna.c */
#include "rsna_ap_frame.h"

#define MSG1_INFO (KEYINFO_VER_HMAC_SHA1_AES | KEYINFO_KEY_TYPE | KEYINFO_KEY_ACK)
#define MSG3_INFO (MSG1_INFO | KEYINFO_KEY_MIC | KEYINFO_INSTALL | KEYINFO_SECURE | KEYINFO_ENCRYPTED_DATA)
#define GROUP_INFO (KEYINFO_VER_HMAC_SHA1_AES | KEYINFO_KEY_ACK | KEYINFO_KEY_MIC | KEYINFO_SECURE | KEYINFO_ENCRYPTED_DATA)

static UCHAR ApMac[6] = { 0x02, 0, 0, 0, 0, 0x01 };
static UCHAR StaMac[6] = { 0x02, 0, 0, 0, 0, 0x02 };
static UCHAR ANonce[32] = { 0x11, 0x22, 0x33 };
static UCHAR Ptk[RSNA_PTK_CCMP_LEN];
static NWIFI_ADAPTER Adapter;
static NWIFI_MSM Msm;

static struct
{
    NDIS_IO_WORKITEM_ROUTINE Routine;
    PVOID Context;
} Work[8];
static ULONG WorkCount;

static UCHAR Reply[512];
static ULONG ReplyLength;

static ULONG PairwiseInstalls, GtkInstalls, IgtkInstalls;
static ULONG GtkIndex, IgtkIndex;
static UCHAR GtkKey[16], GtkRsc[6], PairwiseRsc[6];

PVOID NwifiAllocate(SIZE_T Size) { return calloc(1, Size); }
VOID NwifiFree(PVOID Buffer) { free(Buffer); }
PNWIFI_SEND_WAIT NwifiAllocateSendWait(VOID) { return (PNWIFI_SEND_WAIT)Reply; }
VOID NwifiReleaseSendWait(PNWIFI_SEND_WAIT SendWait) { }
NDIS_STATUS NwifiWaitSend(PNWIFI_SEND_WAIT SendWait, ULONG TimeoutMs) { return NDIS_STATUS_SUCCESS; }
VOID NwifiMsmCompleteWorkItem(PNWIFI_MSM Object, NDIS_HANDLE WorkItem) { }
VOID NwifiMsmLinkUp(PNWIFI_MSM Object, BOOLEAN Secure) { }
VOID NwifiQueueNotification(ULONG InterfaceIndex, NWIFI_NOTIFICATION_CODE Code, NDIS_STATUS StatusCode) { HOST_CHECK(FALSE); }

NTSTATUS
WINAPI
BCryptGenRandom(BCRYPT_ALG_HANDLE Algorithm, PUCHAR Buffer, ULONG Length, ULONG Flags)
{
    memset(Buffer, 0x5A, Length);
    return STATUS_SUCCESS;
}

BOOLEAN NwifiMsmQueueWorkItem(PNWIFI_MSM Object, NDIS_IO_WORKITEM_ROUTINE Routine, PVOID Context)
{
    Work[WorkCount].Routine = Routine;
    Work[WorkCount++].Context = Context;
    return TRUE;
}

NDIS_STATUS
NwifiInjectL2Frame(PNWIFI_ADAPTER Object, PUCHAR DestMac, USHORT EtherType, PUCHAR Payload, ULONG PayloadLength,
                   BOOLEAN SendUnencrypted, PNWIFI_SEND_WAIT SendWait)
{
    memcpy(Reply, Payload, PayloadLength);
    ReplyLength = PayloadLength;
    return NDIS_STATUS_SUCCESS;
}

NDIS_STATUS
NwifiDoRequest(PNWIFI_ADAPTER Object, NDIS_REQUEST_TYPE RequestType, NDIS_OID Oid, PVOID Buffer, ULONG Length,
               PULONG BytesProcessed)
{
    if (Oid == OID_DOT11_CIPHER_KEY_MAPPING_KEY)
    {
        PDOT11_BYTE_ARRAY Array = Buffer;
        PDOT11_CIPHER_KEY_MAPPING_KEY_VALUE Value = (PVOID)Array->ucBuffer;
        PDOT11_KEY_ALGO_CCMP Ccmp = (PVOID)Value->ucKey;

        PairwiseInstalls++;
        memcpy(PairwiseRsc, Ccmp->ucIV48Counter, sizeof(PairwiseRsc));
    }
    else if (Oid == OID_DOT11_CIPHER_DEFAULT_KEY)
    {
        PDOT11_CIPHER_DEFAULT_KEY_VALUE Value = Buffer;

        if (Value->AlgorithmId == DOT11_CIPHER_ALGO_CCMP)
        {
            PDOT11_KEY_ALGO_CCMP Ccmp = (PVOID)Value->ucKey;

            GtkInstalls++;
            GtkIndex = Value->uKeyIndex;
            memcpy(GtkKey, Ccmp->ucCCMPKey, sizeof(GtkKey));
            memcpy(GtkRsc, Ccmp->ucIV48Counter, sizeof(GtkRsc));
        }
        else
        {
            HOST_CHECK(Value->AlgorithmId == DOT11_CIPHER_ALGO_BIP);
            IgtkInstalls++;
            IgtkIndex = Value->uKeyIndex;
        }
    }
    return NDIS_STATUS_SUCCESS;
}

static VOID Deliver(PUCHAR Frame, ULONG Length)
{
    ULONG Index;

    PairwiseInstalls = GtkInstalls = IgtkInstalls = 0;
    ReplyLength = 0;
    HOST_CHECK(NwifiSupplicantRxEapol(&Msm, Frame, Length, ApMac, StaMac));
    for (Index = 0; Index < WorkCount; Index++)
        Work[Index].Routine(Work[Index].Context, NULL);
    WorkCount = 0;
}

/* Message 3 or group message 1, with a GTK and an IGTK KDE whose key bytes all equal the given value */
static VOID SendGroupKeys(USHORT KeyInfo, UCHAR Counter, UCHAR GtkId, UCHAR Gtk, UCHAR IgtkId, UCHAR Igtk, const UCHAR Rsc[8])
{
    static const UCHAR Oui[] = { KDE_OUI_0, KDE_OUI_1, KDE_OUI_2 };
    UCHAR Kd[64] = { 0 }, Wrapped[72], Frame[256], Mic[RSNA_SHA1_DIGEST_LEN], Replay[8] = { 0 };
    PUCHAR Body = Frame + EAPOL_HDR_LEN;
    rsna_size Length;
    ULONG Size = 0;

    Kd[Size++] = KDE_IE_VENDOR;
    Kd[Size++] = 4 + 2 + 16;
    memcpy(Kd + Size, Oui, sizeof(Oui));
    Size += sizeof(Oui);
    Kd[Size++] = KDE_TYPE_GTK;
    Kd[Size++] = GtkId;
    Kd[Size++] = 0;
    memset(Kd + Size, Gtk, 16);
    Size += 16;

    Kd[Size++] = KDE_IE_VENDOR;
    Kd[Size++] = 4 + 2 + RSNA_IPN_LEN + 16;
    memcpy(Kd + Size, Oui, sizeof(Oui));
    Size += sizeof(Oui);
    Kd[Size++] = KDE_TYPE_IGTK;
    Kd[Size++] = IgtkId;
    Kd[Size++] = 0;
    Kd[Size] = Counter;
    Size += RSNA_IPN_LEN;
    memset(Kd + Size, Igtk, 16);
    Size += 16;

    Kd[Size] = KDE_IE_VENDOR;
    RsnaAesWrap(Ptk + RSNA_KCK_LEN, 128, Kd, sizeof(Kd) / 8, Wrapped);

    Replay[7] = Counter;
    Length = ApBuildKeyFrame(Frame, KeyInfo, Replay, ANonce, NULL, NULL, Wrapped, sizeof(Wrapped));
    memcpy(Body + KEYDESC_OFF_RSC, Rsc, 8);
    RsnaHmacSha1(Ptk, RSNA_KCK_LEN, Frame, Length, Mic);
    memcpy(Body + KEYDESC_OFF_MIC, Mic, KEYDESC_MIC_LEN);
    Deliver(Frame, Length);
}

int main(void)
{
    static const UCHAR Pmk[RSNA_PMK_LEN] = { 1, 2, 3, 4 };
    static const UCHAR Rsc[][8] =
    {
        { 0x01, 0x02, 0x03, 0x04, 0x05, 0x06 },
        { 0x11, 0x12, 0x13, 0x14, 0x15, 0x16 },
        { 0x21, 0x22, 0x23, 0x24, 0x25, 0x26 },
        { 0x31, 0x32, 0x33, 0x34, 0x35, 0x36 },
    };
    static const UCHAR Zero[6] = { 0 };
    UCHAR Frame[256], Replay[8] = { 0, 0, 0, 0, 0, 0, 0, 1 };
    NWIFI_SUPPLICANT *Sup = calloc(1, sizeof(*Sup));
    rsna_size Length;

    Msm.Adapter = &Adapter;
    NdisAllocateSpinLock(&Msm.Lock);
    memcpy(Msm.CurrentBssid, ApMac, sizeof(ApMac));
    Msm.Supplicant = Sup;
    HOST_CHECK(RsnaInitWithPmk(&Sup->Ctx, (const rsna_u8 *)"net", 3, Pmk) == RSNA_OK);
    RsnaSetStaAddr(&Sup->Ctx, StaMac);
    RsnaSetRandom(&Sup->Ctx, NwifiSupplicantRandom, Sup);
    Sup->RandomAvailable = sizeof(Sup->RandomPool);
    Sup->Initialised = TRUE;
    Sup->AssociationKnown = TRUE;

    Length = ApBuildKeyFrame(Frame, MSG1_INFO, Replay, ANonce, NULL, NULL, NULL, 0);
    Deliver(Frame, Length);
    HOST_CHECK(ReplyLength >= EAPOL_HDR_LEN + KEYDESC_FIXED_LEN);
    RsnaDerivePtk(Pmk, ApMac, StaMac, ANonce, Reply + EAPOL_HDR_LEN + KEYDESC_OFF_NONCE, Ptk, sizeof(Ptk));

    SendGroupKeys(MSG3_INFO, 2, 1, 0xA1, 4, 0xB1, Rsc[0]);
    HOST_CHECK(PairwiseInstalls == 1 && GtkInstalls == 1 && IgtkInstalls == 1);
    HOST_CHECK(GtkIndex == 1 && GtkKey[0] == 0xA1 && IgtkIndex == 4);
    HOST_CHECK(RtlEqualMemory(PairwiseRsc, Zero, sizeof(Zero)));
    HOST_CHECK_MSG(RtlEqualMemory(GtkRsc, Rsc[0], sizeof(GtkRsc)), "message 3 GTK counter starts %02x %02x", GtkRsc[0], GtkRsc[1]);

    /* The access point did not get group message 2: the same keys again under a new replay counter */
    SendGroupKeys(GROUP_INFO, 3, 1, 0xA1, 4, 0xB1, Rsc[1]);
    HOST_CHECK(ReplyLength != 0);
    HOST_CHECK_MSG(GtkInstalls == 0, "the GTK in use was installed %u more times", GtkInstalls);
    HOST_CHECK_MSG(IgtkInstalls == 0, "the IGTK in use was installed %u more times", IgtkInstalls);

    SendGroupKeys(MSG3_INFO, 4, 1, 0xA1, 4, 0xB1, Rsc[1]);
    HOST_CHECK(ReplyLength != 0);
    HOST_CHECK(PairwiseInstalls == 0 && GtkInstalls == 0 && IgtkInstalls == 0);

    SendGroupKeys(GROUP_INFO, 5, 2, 0xA2, 4, 0xB1, Rsc[2]);
    HOST_CHECK(GtkInstalls == 1 && GtkIndex == 2 && GtkKey[0] == 0xA2);
    HOST_CHECK_MSG(RtlEqualMemory(GtkRsc, Rsc[2], sizeof(GtkRsc)), "new GTK counter starts %02x %02x", GtkRsc[0], GtkRsc[1]);
    HOST_CHECK_MSG(IgtkInstalls == 0, "the IGTK in use was installed %u more times", IgtkInstalls);

    SendGroupKeys(GROUP_INFO, 6, 2, 0xA2, 5, 0xB2, Rsc[3]);
    HOST_CHECK_MSG(GtkInstalls == 0, "the GTK in use was installed %u more times", GtkInstalls);
    HOST_CHECK(IgtkInstalls == 1 && IgtkIndex == 5);

    /* The same bytes under another key id are another key */
    SendGroupKeys(GROUP_INFO, 7, 1, 0xA2, 5, 0xB2, Rsc[3]);
    HOST_CHECK(GtkInstalls == 1 && GtkIndex == 1 && IgtkInstalls == 0);

    SendGroupKeys(GROUP_INFO, 7, 2, 0xA3, 4, 0xB3, Rsc[3]);
    HOST_CHECK(ReplyLength == 0 && GtkInstalls == 0 && IgtkInstalls == 0);

    free(Sup);
    return HOST_CHECK_DONE();
}
