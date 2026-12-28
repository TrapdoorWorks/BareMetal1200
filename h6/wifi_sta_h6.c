/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * See wifi_sta_h6.h; the frames are those of IEEE 802.11 and 802.11i.
 */
#include "wifi_sta_h6.h"

#define HEADER          24
#define CCMP_HEADER     8
#define CCMP_CHECK      8
#define EAPOL_KEY       99      /* bytes of an EAPOL-Key frame before its key data */

/* key information */
#define KI_PAIRWISE     0x0008
#define KI_INSTALL      0x0040
#define KI_ACK          0x0080
#define KI_MIC          0x0100
#define KI_SECURE       0x0200
#define KI_ENCRYPTED    0x1000

static const uint8_t rsn_ie[22] = { 48, 20, 1, 0, 0x00, 0x0f, 0xac, 4, 1, 0, 0x00, 0x0f, 0xac, 4,
                                    1, 0, 0x00, 0x0f, 0xac, 2, 0, 0 };

static void put(uint8_t *to, const uint8_t *from, int n)
{
    for (int i = 0; i < n; i++)
        to[i] = from[i];
}

static int same(const uint8_t *a, const uint8_t *b, int n)
{
    uint8_t differ = 0;
    for (int i = 0; i < n; i++)
        differ |= (uint8_t)(a[i] ^ b[i]);
    return !differ;
}

static void zero(uint8_t *p, int n)
{
    for (int i = 0; i < n; i++)
        p[i] = 0;
}

/* a frame's header in sta->out: its address 3 is the last argument */
static void header(h6_sta_t *s, uint8_t type, uint8_t flags, const uint8_t *third)
{
    uint8_t *f = s->out;

    f[0] = type;
    f[1] = flags;
    f[2] = f[3] = 0;
    put(f + 4, s->bssid, 6);
    put(f + 10, s->mac, 6);
    put(f + 16, third, 6);
    s->sequence = (uint16_t)((s->sequence + 1) & 0xfff);
    f[22] = (uint8_t)(s->sequence << 4);
    f[23] = (uint8_t)(s->sequence >> 4);
}

static void ask_auth(h6_sta_t *s)
{
    static const uint8_t body[6] = { 0, 0, 1, 0, 0, 0 };       /* open system, first of two */

    header(s, 0xb0, 0, s->bssid);
    put(s->out + HEADER, body, 6);
    s->send(s->ctx, s->out, HEADER + 6, H6_STA_MANAGEMENT);
}

static void ask_assoc(h6_sta_t *s)
{
    static const uint8_t rates[] = { 1, 8, 0x82, 0x84, 0x8b, 0x96, 0x0c, 0x12, 0x18, 0x24,
                                     50, 4, 0x30, 0x48, 0x60, 0x6c };
    uint8_t *f = s->out;
    int n = HEADER;

    header(s, 0x00, 0, s->bssid);
    f[n++] = 0x31;                      /* infrastructure, encrypted, short preamble */
    f[n++] = 0x04;                      /* short slots */
    f[n++] = 10;                        /* listen interval */
    f[n++] = 0;
    f[n++] = 0;
    f[n++] = s->ssid_length;
    put(f + n, s->ssid, s->ssid_length);
    n += s->ssid_length;
    put(f + n, rates, sizeof rates);
    n += sizeof rates;
    put(f + n, rsn_ie, sizeof rsn_ie);
    n += sizeof rsn_ie;
    s->send(s->ctx, f, n, H6_STA_MANAGEMENT);
}

static void begin(h6_sta_t *s)
{
    s->state = H6_STA_AUTH;
    s->since_ms = s->sent_ms = s->now_ms;
    s->resent = 0;
    s->have_ptk = s->installed = s->fresh = s->have_replay = 0;
    for (int i = 0; i < 4; i++)
        s->have_group[i] = 0;
    s->tries++;
    ask_auth(s);
}

static void lose(h6_sta_t *s, const char *why)
{
    s->trouble = why;
    s->state = H6_STA_IDLE;
    s->since_ms = s->now_ms;
}

void h6_sta_start(h6_sta_t *s, const uint8_t mac[6], const uint8_t bssid[6], const uint8_t *ssid, int ssid_length,
                  const uint8_t psk[32], uint64_t seed, uint32_t now_ms)
{
    uint8_t text[14];

    put(s->mac, mac, 6);
    put(s->bssid, bssid, 6);
    s->ssid_length = (uint8_t)(ssid_length > 32 ? 32 : ssid_length);
    put(s->ssid, ssid, s->ssid_length);
    put(s->psk, psk, 32);
    for (int i = 0; i < 8; i++)
        text[i] = (uint8_t)(seed >> (8 * i));
    put(text + 8, mac, 6);
    h6_sha1(text, sizeof text, s->seed);
    s->trouble = 0;
    s->tries = 0;
    s->sequence = 0;
    s->tx_number = 0;
    s->now_ms = now_ms;
    begin(s);
}

void h6_sta_tick(h6_sta_t *s, uint32_t now_ms)
{
    s->now_ms = now_ms;
    switch (s->state) {
    case H6_STA_IDLE:
        if (s->tries && now_ms - s->since_ms >= 3000)
            begin(s);
        break;
    case H6_STA_AUTH:
    case H6_STA_ASSOC:
        if (now_ms - s->sent_ms < 300)
            break;
        if (++s->resent > 5) {
            lose(s, s->state == H6_STA_AUTH ? "the access point did not answer" : "it did not answer the request to join");
            break;
        }
        s->sent_ms = now_ms;
        if (s->state == H6_STA_AUTH)
            ask_auth(s);
        else
            ask_assoc(s);
        break;
    case H6_STA_KEYS:
        if (now_ms - s->since_ms >= 5000)
            lose(s, "the key exchange did not finish");
        break;
    }
}

/* ---- CCMP --------------------------------------------------------------------------------------------------------- */

static int header_length(const uint8_t *f)
{
    int qos = (f[0] & 0x8c) == 0x88;
    return HEADER + (qos ? 2 + (f[1] & 0x80 ? 4 : 0) : 0);
}

/* the nonce and the extra data CCM checks, from a data frame's header: the extra data's length */
static int ccmp_parts(const uint8_t *f, uint64_t number, uint8_t nonce[13], uint8_t aad[30])
{
    int qos = (f[0] & 0x8c) == 0x88, n = 22;

    nonce[0] = qos ? f[24] & 0x0f : 0;
    put(nonce + 1, f + 10, 6);
    for (int i = 0; i < 6; i++)
        nonce[7 + i] = (uint8_t)(number >> (40 - 8 * i));
    aad[0] = f[0] & 0x8f;
    aad[1] = (uint8_t)((f[1] & (qos ? 0x47 : 0xc7)) | 0x40);
    put(aad + 2, f + 4, 18);
    aad[20] = f[22] & 0x0f;
    aad[21] = 0;
    if (qos) {
        aad[n++] = f[24] & 0x0f;
        aad[n++] = 0;
    }
    return n;
}

/* send a data frame: what follows the header is body, encrypted if protect */
static void send_data(h6_sta_t *s, const uint8_t *to, uint16_t type, const uint8_t *body, int n, int protect, int kind)
{
    static const uint8_t snap[6] = { 0xaa, 0xaa, 0x03, 0, 0, 0 };
    uint8_t *f = s->out, *p = f + HEADER + (protect ? CCMP_HEADER : 0);

    header(s, 0x08, (uint8_t)(0x01 | (protect ? 0x40 : 0)), to);
    put(p, snap, 6);
    p[6] = (uint8_t)(type >> 8);
    p[7] = (uint8_t)type;
    put(p + 8, body, n);
    n += 8;
    if (protect) {
        uint64_t number = ++s->tx_number;
        uint8_t *c = f + HEADER, nonce[13], aad[30];

        c[0] = (uint8_t)number;
        c[1] = (uint8_t)(number >> 8);
        c[2] = 0;
        c[3] = 0x20;                    /* extended, key 0 */
        for (int i = 2; i < 6; i++)
            c[2 + i] = (uint8_t)(number >> (8 * i));
        int an = ccmp_parts(f, number, nonce, aad);
        h6_ccm_encrypt(&s->pairwise, nonce, aad, (uint32_t)an, p, (uint32_t)n, p);
        n += CCMP_HEADER + CCMP_CHECK;
    }
    s->send(s->ctx, f, HEADER + n, kind);
}

/* ---- the handshake ------------------------------------------------------------------------------------------------ */

/* answer with an EAPOL-Key frame */
static void key_answer(h6_sta_t *s, uint8_t version, uint16_t info, const uint8_t *replay, const uint8_t *nonce,
                       const uint8_t *data, int n, int protect)
{
    static uint8_t e[EAPOL_KEY + sizeof rsn_ie];
    uint8_t mic[20];

    zero(e, sizeof e);
    e[0] = version;
    e[1] = 3;
    e[3] = (uint8_t)(EAPOL_KEY - 4 + n);
    e[4] = 2;                           /* RSN */
    e[5] = (uint8_t)(info >> 8);
    e[6] = (uint8_t)info;
    put(e + 9, replay, 8);
    if (nonce)
        put(e + 17, nonce, 32);
    e[98] = (uint8_t)n;
    put(e + EAPOL_KEY, data, n);
    h6_hmac_sha1(s->ptk, 16, e, (uint32_t)(EAPOL_KEY + n), e, 0, mic);
    put(e + 81, mic, 16);
    send_data(s, s->bssid, 0x888e, e, EAPOL_KEY + n, protect, H6_STA_MANAGEMENT);
}

static int mic_fits(h6_sta_t *s, const uint8_t *e, int n)
{
    static uint8_t copy[512];
    uint8_t mic[20];

    if (n > (int)sizeof copy)
        return 0;
    put(copy, e, n);
    zero(copy + 81, 16);
    h6_hmac_sha1(s->ptk, 16, copy, (uint32_t)n, copy, 0, mic);
    return same(mic, e + 81, 16);
}

/* the group key in the handshake's key data, which the KEK wraps */
static int group_key(h6_sta_t *s, const uint8_t *e, int n)
{
    static uint8_t plain[512];
    int wrapped = e[97] << 8 | e[98];

    if (EAPOL_KEY + wrapped > n || wrapped > (int)sizeof plain + 8 ||
        h6_aes_unwrap(s->ptk + 16, e + EAPOL_KEY, (uint32_t)wrapped, plain))
        return -1;
    for (int at = 0; at + 2 <= wrapped - 8 && at + 2 + plain[at + 1] <= wrapped - 8; at += 2 + plain[at + 1]) {
        const uint8_t *k = plain + at;
        if (k[0] != 0xdd || k[1] < 6 || k[2] != 0x00 || k[3] != 0x0f || k[4] != 0xac || k[5] != 1)
            continue;
        if (k[1] != 22)
            return -1;                  /* not CCMP's 16 bytes */
        int id = k[6] & 3;
        if (!s->have_group[id] || !same(s->group_key[id], k + 8, 16)) {
            uint64_t from = 0;          /* the first packet number to take, from the frame's RSC */
            for (int i = 5; i >= 0; i--)
                from = from << 8 | e[65 + i];
            put(s->group_key[id], k + 8, 16);
            h6_aes_key(&s->group[id], k + 8);
            s->group_number[id] = from;
            s->have_group[id] = 1;
        }
        return 0;
    }
    return -1;
}

static void eapol(h6_sta_t *s, const uint8_t *e, int n, int was_protected)
{
    if (n < EAPOL_KEY || e[1] != 3 || e[4] != 2)
        return;
    int length = 4 + (e[2] << 8 | e[3]);
    if (length < EAPOL_KEY || length > n)
        return;
    uint16_t info = (uint16_t)(e[5] << 8 | e[6]);
    uint64_t replay = 0;
    for (int i = 0; i < 8; i++)
        replay = replay << 8 | e[9 + i];
    if ((info & 7) != 2 || !(info & KI_ACK))
        return;

    if ((info & (KI_PAIRWISE | KI_MIC)) == KI_PAIRWISE) {       /* the first of the four */
        uint8_t data[76], nonce_from[60], digest[20];
        int low = 0;

        if (s->state != H6_STA_KEYS && s->state != H6_STA_UP)
            return;
        if (s->have_replay && replay <= s->replay)
            return;
        /* the same one asked again gets the same answer: the access point may be holding the first */
        if (!s->have_ptk || !same(s->anonce, e + 17, 32)) {
            put(s->anonce, e + 17, 32);
            put(nonce_from, s->seed, 20);
            put(nonce_from + 20, s->anonce, 32);
            for (int i = 0; i < 8; i++)
                nonce_from[52 + i] = (uint8_t)((replay + s->tries * 0x100000000ull + s->now_ms) >> (8 * i));
            h6_sha1(nonce_from, sizeof nonce_from, digest);
            put(s->snonce, digest, 20);
            nonce_from[0] ^= 0xff;
            h6_sha1(nonce_from, sizeof nonce_from, digest);
            put(s->snonce + 20, digest, 12);

            while (low < 6 && s->mac[low] == s->bssid[low])
                low++;
            int ap_first = low < 6 && s->bssid[low] < s->mac[low];
            put(data, ap_first ? s->bssid : s->mac, 6);
            put(data + 6, ap_first ? s->mac : s->bssid, 6);
            for (low = 0; low < 32 && s->anonce[low] == s->snonce[low]; )
                low++;
            ap_first = low < 32 && s->anonce[low] < s->snonce[low];
            put(data + 12, ap_first ? s->anonce : s->snonce, 32);
            put(data + 44, ap_first ? s->snonce : s->anonce, 32);
            h6_wpa_prf(s->psk, "Pairwise key expansion", data, sizeof data, s->ptk, 48);
            s->have_ptk = s->fresh = 1;
        }
        key_answer(s, e[0], 2 | KI_PAIRWISE | KI_MIC, e + 9, s->snonce, rsn_ie, sizeof rsn_ie, was_protected);
        return;
    }

    if (!s->have_ptk || !(info & KI_MIC) || !mic_fits(s, e, length))
        return;
    if (s->have_replay && replay <= s->replay)
        return;

    if (info & KI_PAIRWISE) {                                   /* the third */
        if (!(info & KI_INSTALL) || !(info & KI_ENCRYPTED) || !same(s->anonce, e + 17, 32) || group_key(s, e, length))
            return;
        s->replay = replay;
        s->have_replay = 1;
        key_answer(s, e[0], 2 | KI_PAIRWISE | KI_MIC | KI_SECURE, e + 9, 0, 0, 0, was_protected);
        if (s->fresh) {                 /* never again for one key: its packet numbers must not start over */
            h6_aes_key(&s->pairwise, s->ptk + 32);
            s->tx_number = s->rx_number = 0;
            s->installed = 1;
            s->fresh = 0;
        }
        s->state = H6_STA_UP;
        s->trouble = 0;
    } else if (s->state == H6_STA_UP && (info & KI_ENCRYPTED) && !group_key(s, e, length)) {
        s->replay = replay;
        s->have_replay = 1;
        key_answer(s, e[0], 2 | KI_MIC | KI_SECURE, e + 9, 0, 0, 0, was_protected);
    }
}

/* ---- what is received --------------------------------------------------------------------------------------------- */

static int data_frame(h6_sta_t *s, const uint8_t *f, int length, uint8_t *ether, int most)
{
    static uint8_t plain[H6_STA_FRAME_MOST];
    int h = header_length(f), group = f[4] & 1, protect = f[1] & 0x40;
    const uint8_t *p;
    int n;

    if ((f[1] & 0x03) != 0x02 || (f[22] & 0x0f) || (f[1] & 0x04) || length < h)
        return 0;                       /* not from the access point, or a fragment */
    if (!group && !same(f + 4, s->mac, 6))
        return 0;
    if (same(f + 16, s->mac, 6))
        return 0;                       /* its own, sent back to everyone */
    if ((f[0] & 0x8c) == 0x88 && (f[24] & 0x80))
        return 0;                       /* several in one, which was not asked for */
    p = f + h;
    n = length - h;

    if (protect) {
        uint8_t nonce[13], aad[30];
        uint64_t number = 0, *last;
        const h6_aes_t *key;

        if (n < CCMP_HEADER + CCMP_CHECK || !(p[3] & 0x20) || n > (int)sizeof plain)
            return 0;
        number = p[0] | (uint64_t)p[1] << 8;
        for (int i = 2; i < 6; i++)
            number |= (uint64_t)p[2 + i] << (8 * i);
        if (group) {
            int id = p[3] >> 6;
            if (!s->have_group[id])
                return 0;
            key = &s->group[id];
            last = &s->group_number[id];
        } else {
            if (!s->installed)
                return 0;
            key = &s->pairwise;
            last = &s->rx_number;
        }
        if (number <= *last)
            return 0;                   /* heard before */
        int an = ccmp_parts(f, number, nonce, aad);
        n -= CCMP_HEADER + CCMP_CHECK;
        if (h6_ccm_decrypt(key, nonce, aad, (uint32_t)an, p + CCMP_HEADER, (uint32_t)n, plain))
            return 0;
        *last = number;
        p = plain;
    }

    if (n < 8 || p[0] != 0xaa || p[1] != 0xaa || p[2] != 0x03)
        return 0;
    uint16_t type = (uint16_t)(p[6] << 8 | p[7]);
    if (type == 0x888e) {
        if (!group)
            eapol(s, p + 8, n - 8, protect != 0);
        return 0;
    }
    if (!protect || s->state != H6_STA_UP || n - 8 + 14 > most)
        return 0;                       /* nothing unencrypted gets through */
    put(ether, f + 4, 6);
    put(ether + 6, f + 16, 6);
    put(ether + 12, p + 6, n - 6);
    return n + 6;
}

int h6_sta_receive(h6_sta_t *s, const uint8_t *f, int length, uint8_t *ether, int most)
{
    if (length < HEADER || s->state == H6_STA_IDLE || !same(f + 10, s->bssid, 6))
        return 0;
    if ((f[0] & 0x0c) == 0x08)
        return (f[0] & 0x40) ? 0 : data_frame(s, f, length, ether, most);    /* not the ones with nothing in them */
    if (!same(f + 4, s->mac, 6) && !(f[4] & 1))
        return 0;

    if (f[0] == 0xb0 && s->state == H6_STA_AUTH && length >= HEADER + 6 && f[HEADER + 2] == 2) {
        if (f[HEADER + 4] || f[HEADER + 5]) {
            lose(s, "the access point refused authentication");
            return 0;
        }
        s->state = H6_STA_ASSOC;
        s->sent_ms = s->now_ms;
        s->resent = 0;
        ask_assoc(s);
    } else if (f[0] == 0x10 && s->state == H6_STA_ASSOC && length >= HEADER + 6) {
        if (f[HEADER + 2] || f[HEADER + 3]) {
            lose(s, "the access point refused the request to join");
            return 0;
        }
        s->aid = (uint32_t)(f[HEADER + 4] | f[HEADER + 5] << 8) & 0x3fff;
        s->state = H6_STA_KEYS;
        s->since_ms = s->now_ms;
    } else if (f[0] == 0xc0 || f[0] == 0xa0) {
        lose(s, s->state == H6_STA_KEYS && s->have_ptk ? "turned away during the key exchange: is the passphrase right?"
                                                       : "the access point ended the connection");
    }
    return 0;
}

int h6_sta_send(h6_sta_t *s, const uint8_t *ether, int length)
{
    if (s->state != H6_STA_UP || length < 14 || length > 1514)
        return -1;
    send_data(s, ether, (uint16_t)(ether[12] << 8 | ether[13]), ether + 14, length - 14, 1, H6_STA_DATA);
    return 0;
}
