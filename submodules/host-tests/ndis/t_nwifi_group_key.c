/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     WPA2 keys nwifi gives the miniport: group and pairwise rekeys, no key installed twice, forged frames ignored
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
static const UCHAR Pmk[RSNA_PMK_LEN] = { 1, 2, 3, 4 };
static UCHAR Ptk[RSNA_PTK_CCMP_LEN];
static NWIFI_ADAPTER Adapter;
static NWIFI_MSM Msm;

static struct
{
    NDIS_IO_WORKITEM_ROUTINE Routine;
    PVOID Context;
} Work[8];
static ULONG WorkCount;

static BOOLEAN HoldWork;

static UCHAR Reply[512];
static ULONG ReplyLength;
static BOOLEAN ReplyUnencrypted;

static ULONG PairwiseInstalls, GtkInstalls, IgtkInstalls;
static UCHAR PairwiseKey[16];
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
    static UCHAR Next;
    ULONG Index;

    for (Index = 0; Index < Length; Index++)
        Buffer[Index] = Next++;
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
    ReplyUnencrypted = SendUnencrypted;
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

        HOST_CHECK_MSG(ReplyLength != 0, "the pairwise key went in before message 4 left");
        PairwiseInstalls++;
        memcpy(PairwiseKey, Ccmp->ucCCMPKey, sizeof(PairwiseKey));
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

static VOID RunWork(VOID)
{
    ULONG Index;

    for (Index = 0; Index < WorkCount; Index++)
        Work[Index].Routine(Work[Index].Context, NULL);
    WorkCount = 0;
}

static ULONG InstallsQueued(VOID)
{
    ULONG Index, Count = 0;

    for (Index = 0; Index < WorkCount; Index++)
        Count += Work[Index].Routine != NwifiSupplicantRefillRandomWorker;
    return Count;
}

static VOID Deliver(PUCHAR Frame, ULONG Length)
{
    PairwiseInstalls = GtkInstalls = IgtkInstalls = 0;
    ReplyLength = 0;
    HOST_CHECK(NwifiSupplicantRxEapol(&Msm, Frame, Length, ApMac, StaMac));
    if (!HoldWork)
        RunWork();
}

static BOOLEAN ReplyMicMatches(const UCHAR *Key)
{
    UCHAR Frame[sizeof(Reply)], Mic[RSNA_SHA1_DIGEST_LEN];

    if (ReplyLength < EAPOL_HDR_LEN + KEYDESC_FIXED_LEN)
        return FALSE;
    memcpy(Frame, Reply, ReplyLength);
    memset(Frame + EAPOL_HDR_LEN + KEYDESC_OFF_MIC, 0, KEYDESC_MIC_LEN);
    RsnaHmacSha1(Key, RSNA_KCK_LEN, Frame, ReplyLength, Mic);
    return memcmp(Mic, Reply + EAPOL_HDR_LEN + KEYDESC_OFF_MIC, KEYDESC_MIC_LEN) == 0;
}

/* Message 1, and the PTK the access point derives from the message 2 it gets back */
static VOID SendMsg1(UCHAR Counter, const UCHAR *Nonce, PUCHAR NewPtk)
{
    UCHAR Frame[256], Replay[8] = { 0 };
    rsna_size Length;

    Replay[7] = Counter;
    Length = ApBuildKeyFrame(Frame, MSG1_INFO, Replay, Nonce, NULL, NULL, NULL, 0);
    Deliver(Frame, Length);
    HOST_CHECK(ReplyLength >= EAPOL_HDR_LEN + KEYDESC_FIXED_LEN);
    RsnaDerivePtk(Pmk, ApMac, StaMac, Nonce, Reply + EAPOL_HDR_LEN + KEYDESC_OFF_NONCE, NewPtk, sizeof(Ptk));
    HOST_CHECK(ReplyMicMatches(NewPtk));
}

/* Message 3 or group message 1, with a GTK and an IGTK KDE whose key bytes all equal the given value */
static rsna_size BuildGroupKeys(PUCHAR Frame, USHORT KeyInfo, UCHAR Counter, UCHAR GtkId, UCHAR Gtk, UCHAR IgtkId,
                                UCHAR Igtk, const UCHAR Rsc[8])
{
    static const UCHAR Oui[] = { KDE_OUI_0, KDE_OUI_1, KDE_OUI_2 };
    UCHAR Kd[64] = { 0 }, Wrapped[72], Mic[RSNA_SHA1_DIGEST_LEN], Replay[8] = { 0 };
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
    return Length;
}

static VOID SendGroupKeys(USHORT KeyInfo, UCHAR Counter, UCHAR GtkId, UCHAR Gtk, UCHAR IgtkId, UCHAR Igtk, const UCHAR Rsc[8])
{
    UCHAR Frame[256];

    Deliver(Frame, BuildGroupKeys(Frame, KeyInfo, Counter, GtkId, Gtk, IgtkId, Igtk, Rsc));
}

int main(void)
{
    static const UCHAR Rsc[][8] =
    {
        { 0x01, 0x02, 0x03, 0x04, 0x05, 0x06 },
        { 0x11, 0x12, 0x13, 0x14, 0x15, 0x16 },
        { 0x21, 0x22, 0x23, 0x24, 0x25, 0x26 },
        { 0x31, 0x32, 0x33, 0x34, 0x35, 0x36 },
    };
    static const UCHAR Zero[6] = { 0 };
    UCHAR Frame[256], Forged[32], Unused[RSNA_PTK_CCMP_LEN];
    NWIFI_SUPPLICANT *Sup = calloc(1, sizeof(*Sup));
    rsna_size Length;
    ULONG Index;

    Msm.Adapter = &Adapter;
    NdisAllocateSpinLock(&Msm.Lock);
    memcpy(Msm.CurrentBssid, ApMac, sizeof(ApMac));
    Msm.Supplicant = Sup;
    HOST_CHECK(RsnaInitWithPmk(&Sup->Ctx, (const rsna_u8 *)"net", 3, Pmk) == RSNA_OK);
    RsnaSetStaAddr(&Sup->Ctx, StaMac);
    RsnaSetRandom(&Sup->Ctx, NwifiSupplicantRandom, Sup);
    for (Index = 0; Index < sizeof(Sup->RandomPool); Index++)
        Sup->RandomPool[Index] = (UCHAR)Index;
    Sup->RandomAvailable = sizeof(Sup->RandomPool);
    Sup->Initialised = TRUE;
    Sup->AssociationKnown = TRUE;

    SendMsg1(1, ANonce, Ptk);
    HOST_CHECK(ReplyUnencrypted);

    SendGroupKeys(MSG3_INFO, 2, 1, 0xA1, 4, 0xB1, Rsc[0]);
    HOST_CHECK(PairwiseInstalls == 1 && GtkInstalls == 1 && IgtkInstalls == 1);
    HOST_CHECK(ReplyUnencrypted && ReplyMicMatches(Ptk));
    HOST_CHECK(GtkIndex == 1 && GtkKey[0] == 0xA1 && IgtkIndex == 4);
    HOST_CHECK(RtlEqualMemory(PairwiseRsc, Zero, sizeof(Zero)));
    HOST_CHECK_MSG(RtlEqualMemory(GtkRsc, Rsc[0], sizeof(GtkRsc)), "message 3 GTK counter starts %02x %02x", GtkRsc[0], GtkRsc[1]);

    /* The access point did not get group message 2: the same keys again under a new replay counter */
    SendGroupKeys(GROUP_INFO, 3, 1, 0xA1, 4, 0xB1, Rsc[1]);
    HOST_CHECK(ReplyLength != 0 && !ReplyUnencrypted);
    HOST_CHECK_MSG(GtkInstalls == 0, "the GTK in use was installed %u more times", GtkInstalls);
    HOST_CHECK_MSG(IgtkInstalls == 0, "the IGTK in use was installed %u more times", IgtkInstalls);

    SendGroupKeys(MSG3_INFO, 4, 1, 0xA1, 4, 0xB1, Rsc[1]);
    HOST_CHECK(ReplyLength != 0 && ReplyUnencrypted);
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

    /* The counter in use again on a pairwise frame: message 4 answers it only with a good MIC */
    SendGroupKeys(MSG3_INFO, 7, 1, 0xA2, 5, 0xB2, Rsc[3]);
    HOST_CHECK(ReplyMicMatches(Ptk) && PairwiseInstalls == 0 && GtkInstalls == 0);
    Length = BuildGroupKeys(Frame, MSG3_INFO, 7, 1, 0xA2, 5, 0xB2, Rsc[3]);
    Frame[EAPOL_HDR_LEN + KEYDESC_OFF_MIC] ^= 1;
    Deliver(Frame, Length);
    HOST_CHECK_MSG(ReplyLength == 0, "message 4 answered a bad MIC");

    /* A forged message 1 has no MIC: it must not cost the keys or the replay counter in use */
    memset(Forged, 0x33, sizeof(Forged));
    SendMsg1(200, Forged, Unused);
    SendGroupKeys(GROUP_INFO, 8, 2, 0xA4, 5, 0xB2, Rsc[3]);
    HOST_CHECK_MSG(ReplyMicMatches(Ptk) && GtkInstalls == 1 && GtkKey[0] == 0xA4,
                   "group message 1 refused after a forged message 1");
    SendGroupKeys(MSG3_INFO, 9, 2, 0xA4, 5, 0xB2, Rsc[3]);
    HOST_CHECK(ReplyMicMatches(Ptk) && PairwiseInstalls == 0 && GtkInstalls == 0);

    /* Pairwise rekey: protected by the pairwise key in use until message 4 has left */
    memset(ANonce, 0x44, sizeof(ANonce));
    SendMsg1(10, ANonce, Ptk);
    HOST_CHECK_MSG(!ReplyUnencrypted, "rekey message 2 sent unencrypted");
    SendGroupKeys(MSG3_INFO, 11, 2, 0xA4, 5, 0xB2, Rsc[3]);
    HOST_CHECK_MSG(PairwiseInstalls == 1 && RtlEqualMemory(PairwiseKey, Ptk + 32, sizeof(PairwiseKey)),
                   "the new pairwise key was installed %u times", PairwiseInstalls);
    HOST_CHECK(ReplyMicMatches(Ptk));
    HOST_CHECK_MSG(!ReplyUnencrypted, "rekey message 4 sent unencrypted");
    HOST_CHECK(GtkInstalls == 0 && IgtkInstalls == 0);

    /* Its message 3 again, with a newer and then the same counter: no key goes in twice */
    SendGroupKeys(MSG3_INFO, 12, 2, 0xA4, 5, 0xB2, Rsc[3]);
    HOST_CHECK(ReplyMicMatches(Ptk) && PairwiseInstalls == 0 && GtkInstalls == 0);
    SendGroupKeys(MSG3_INFO, 12, 2, 0xA4, 5, 0xB2, Rsc[3]);
    HOST_CHECK(ReplyMicMatches(Ptk) && PairwiseInstalls == 0 && GtkInstalls == 0);
    SendGroupKeys(GROUP_INFO, 13, 1, 0xA5, 5, 0xB2, Rsc[3]);
    HOST_CHECK(ReplyMicMatches(Ptk) && !ReplyUnencrypted && GtkInstalls == 1 && GtkKey[0] == 0xA5);

    /* A rekey message 3 with a new GTK: one install takes both keys */
    memset(ANonce, 0x55, sizeof(ANonce));
    SendMsg1(14, ANonce, Ptk);
    HoldWork = TRUE;
    SendGroupKeys(MSG3_INFO, 15, 2, 0xA6, 5, 0xB2, Rsc[3]);
    HOST_CHECK(ReplyLength == 0 && InstallsQueued() == 1);
    RunWork();
    HoldWork = FALSE;
    HOST_CHECK(ReplyLength != 0 && PairwiseInstalls == 1 && GtkInstalls == 1 && GtkKey[0] == 0xA6);
    SendGroupKeys(GROUP_INFO, 16, 1, 0xA7, 5, 0xB2, Rsc[3]);
    HOST_CHECK(GtkInstalls == 1 && GtkKey[0] == 0xA7);

    /* A rekey while a group key goes in waits for message 3 again */
    memset(ANonce, 0x66, sizeof(ANonce));
    HoldWork = TRUE;
    SendGroupKeys(GROUP_INFO, 17, 2, 0xA8, 5, 0xB2, Rsc[3]);
    HOST_CHECK(ReplyMicMatches(Ptk) && InstallsQueued() == 1);
    SendMsg1(18, ANonce, Ptk);
    SendGroupKeys(MSG3_INFO, 19, 2, 0xA8, 5, 0xB2, Rsc[3]);
    HOST_CHECK(ReplyLength == 0 && InstallsQueued() == 1);
    RunWork();
    HoldWork = FALSE;
    HOST_CHECK(PairwiseInstalls == 0 && GtkInstalls == 1);
    SendGroupKeys(MSG3_INFO, 20, 2, 0xA8, 5, 0xB2, Rsc[3]);
    HOST_CHECK(ReplyMicMatches(Ptk) && PairwiseInstalls == 1 && GtkInstalls == 0);

    /* A group message during the pairwise install is left for its retransmission */
    memset(ANonce, 0x77, sizeof(ANonce));
    SendMsg1(21, ANonce, Ptk);
    HoldWork = TRUE;
    SendGroupKeys(MSG3_INFO, 22, 2, 0xA8, 5, 0xB2, Rsc[3]);
    SendGroupKeys(GROUP_INFO, 23, 1, 0xA9, 5, 0xB2, Rsc[3]);
    HOST_CHECK(ReplyLength == 0 && InstallsQueued() == 1);
    RunWork();
    HoldWork = FALSE;
    HOST_CHECK(PairwiseInstalls == 1 && GtkInstalls == 1 && GtkKey[0] == 0xA9);
    SendGroupKeys(GROUP_INFO, 24, 1, 0xA9, 5, 0xB2, Rsc[3]);
    HOST_CHECK(ReplyMicMatches(Ptk) && GtkInstalls == 0);

    free(Sup);
    return HOST_CHECK_DONE();
}
