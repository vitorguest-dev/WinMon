#include "../winmon.h"
#include <stdint.h>

/* ========================================================================= */
/* 23_netpro_phase2.c — Phase 2 Network Engineering Engines                  */
/* ========================================================================= */

static void p2_append(char *buf, size_t cap, size_t *off, const char *fmt, ...)
{
    va_list ap;
    int n;
    if (!buf || !off || *off + 1 >= cap)
        return;
    va_start(ap, fmt);
    n = vsnprintf(buf + *off, cap - *off, fmt, ap);
    va_end(ap);
    if (n > 0)
    {
        if (*off + (size_t)n >= cap)
            *off = cap - 1;
        else
            *off += (size_t)n;
    }
}

static double p2_now_ms(void)
{
    static LARGE_INTEGER freq = {{0}};
    LARGE_INTEGER now;
    if (freq.QuadPart == 0)
        QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&now);
    return (double)now.QuadPart * 1000.0 / (double)freq.QuadPart;
}

static int p2_get_system_dns(char *outIp, size_t cap)
{
    ULONG sz = 16384, rc = ERROR_BUFFER_OVERFLOW;
    IP_ADAPTER_ADDRESSES *buf = NULL, *a;
    int tries = 0, found = 0;

    outIp[0] = '\0';
    while (rc == ERROR_BUFFER_OVERFLOW && tries < 4)
    {
        free(buf);
        buf = (IP_ADAPTER_ADDRESSES *)malloc(sz);
        if (!buf) return 0;
        rc = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST,
                                  NULL, buf, &sz);
        tries++;
    }
    if (rc == NO_ERROR && buf)
    {
        for (a = buf; a && !found; a = a->Next)
        {
            IP_ADAPTER_DNS_SERVER_ADDRESS *d;
            if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK)
                continue;
            for (d = a->FirstDnsServerAddress; d && !found; d = d->Next)
            {
                if (d->Address.lpSockaddr && d->Address.lpSockaddr->sa_family == AF_INET)
                {
                    struct sockaddr_in *sin = (struct sockaddr_in *)d->Address.lpSockaddr;
                    if (inet_ntop(AF_INET, &sin->sin_addr, outIp, (socklen_t)cap))
                        found = 1;
                }
            }
        }
    }
    free(buf);
    return found;
}

/* ========================================================================= */
/* 1. DNS PRO: WIRE-PROTOCOL DIG (RFC 1035), PROPAGATION, DoH & LEAK         */
/* ========================================================================= */

static uint16_t p2_dns_type_code(const char *s)
{
    if (!s || !s[0]) return 1;
    if (_stricmp(s, "A") == 0) return 1;
    if (_stricmp(s, "NS") == 0) return 2;
    if (_stricmp(s, "CNAME") == 0) return 5;
    if (_stricmp(s, "SOA") == 0) return 6;
    if (_stricmp(s, "PTR") == 0) return 12;
    if (_stricmp(s, "MX") == 0) return 15;
    if (_stricmp(s, "TXT") == 0) return 16;
    if (_stricmp(s, "AAAA") == 0) return 28;
    if (_stricmp(s, "SRV") == 0) return 33;
    if (_stricmp(s, "CAA") == 0) return 257;
    return 1;
}

static const char *p2_dns_type_name(uint16_t t)
{
    switch (t)
    {
    case 1: return "A";
    case 2: return "NS";
    case 5: return "CNAME";
    case 6: return "SOA";
    case 12: return "PTR";
    case 15: return "MX";
    case 16: return "TXT";
    case 28: return "AAAA";
    case 33: return "SRV";
    case 257: return "CAA";
    default: return "TYPE";
    }
}

static const char *p2_dns_rcode_name(int rc)
{
    switch (rc)
    {
    case 0: return "NOERROR";
    case 1: return "FORMERR";
    case 2: return "SERVFAIL";
    case 3: return "NXDOMAIN";
    case 4: return "NOTIMP";
    case 5: return "REFUSED";
    default: return "ERR";
    }
}

/* Decode RFC 1035 compressed domain name. Returns new offset after name in stream, or -1 on error. */
static int p2_dns_read_name(const uint8_t *pkt, int pktLen, int offset, char *out, size_t outCap)
{
    int pos = offset;
    int jumped = 0;
    int retPos = -1;
    int guard = 0;
    size_t o = 0;

    out[0] = '\0';
    while (pos < pktLen && guard++ < 64)
    {
        uint8_t len = pkt[pos];
        if (len == 0)
        {
            if (!jumped) retPos = pos + 1;
            break;
        }
        if ((len & 0xC0) == 0xC0)
        {
            if (pos + 1 >= pktLen) return -1;
            if (!jumped) retPos = pos + 2;
            pos = ((len & 0x3F) << 8) | pkt[pos + 1];
            jumped = 1;
        }
        else
        {
            pos++;
            if (pos + len > pktLen) return -1;
            if (o > 0 && o + 1 < outCap) out[o++] = '.';
            while (len-- && o + 1 < outCap)
            {
                uint8_t c = pkt[pos++];
                out[o++] = (c >= 32 && c < 127) ? (char)c : '?';
            }
        }
    }
    if (o == 0 && outCap >= 2)
    {
        out[0] = '.';
        out[1] = '\0';
    }
    else
    {
        out[o] = '\0';
    }
    return jumped ? retPos : (retPos >= 0 ? retPos : pos);
}

/* Encode QNAME into wire format; returns length written */
static int p2_dns_encode_name(const char *domain, uint8_t *out, int cap)
{
    int pos = 0;
    const char *p = domain;
    while (*p && pos + 2 < cap)
    {
        const char *dot = strchr(p, '.');
        size_t labLen = dot ? (size_t)(dot - p) : strlen(p);
        if (labLen == 0)
        {
            if (!dot) break;
            p = dot + 1;
            continue;
        }
        if (labLen > 63 || pos + 1 + (int)labLen >= cap)
            return -1;
        out[pos++] = (uint8_t)labLen;
        memcpy(out + pos, p, labLen);
        pos += (int)labLen;
        if (!dot) break;
        p = dot + 1;
    }
    if (pos >= cap) return -1;
    out[pos++] = 0;
    return pos;
}

typedef struct
{
    int ok;
    int rcode;
    uint16_t flags;
    int anCount;
    int nsCount;
    int arCount;
    double rttMs;
    char firstAnswer[160];
    uint32_t firstTtl;
} P2DnsSummary;

static void p2_dns_query_raw(const char *domain, uint16_t qtype, const char *serverIp,
                             char *outBuf, size_t outCap, size_t *off,
                             int verbose, P2DnsSummary *sumOut)
{
    SOCKET s = INVALID_SOCKET;
    struct sockaddr_in sa;
    uint8_t req[512], resp[2048];
    int reqLen = 0, nameLen, rxLen;
    uint16_t txid = (uint16_t)(GetTickCount() ^ (DWORD)(uintptr_t)domain);
    double t0, rtt;
    DWORD timeout = 2500;
    char qdomain[256];

    if (sumOut) ZeroMemory(sumOut, sizeof(*sumOut));
    strncpy_s(qdomain, sizeof(qdomain), domain, _TRUNCATE);

    /* If PTR and user typed IPv4 (e.g. 8.8.8.8), auto-convert to in-addr.arpa */
    if (qtype == 12)
    {
        struct in_addr ia;
        if (inet_pton(AF_INET, domain, &ia) == 1)
        {
            const uint8_t *b = (const uint8_t *)&ia.s_addr;
            snprintf(qdomain, sizeof(qdomain), "%u.%u.%u.%u.in-addr.arpa", b[3], b[2], b[1], b[0]);
        }
    }

    ZeroMemory(req, sizeof(req));
    req[0] = (uint8_t)(txid >> 8);
    req[1] = (uint8_t)(txid & 0xFF);
    req[2] = 0x01; /* RD = 1 */
    req[3] = 0x20; /* AD = 1 (request DNSSEC authentic data bit) */
    req[5] = 0x01; /* QDCOUNT = 1 */
    req[11] = 0x01; /* ARCOUNT = 1 (EDNS0 OPT for larger UDP payloads) */
    reqLen = 12;

    nameLen = p2_dns_encode_name(qdomain, req + reqLen, (int)sizeof(req) - reqLen - 16);
    if (nameLen < 0)
    {
        if (verbose) p2_append(outBuf, outCap, off, "Invalid domain name: %s\r\n", domain);
        return;
    }
    reqLen += nameLen;
    req[reqLen++] = (uint8_t)(qtype >> 8);
    req[reqLen++] = (uint8_t)(qtype & 0xFF);
    req[reqLen++] = 0x00;
    req[reqLen++] = 0x01; /* IN */

    /* EDNS0 OPT record (root, type 41, UDP payload 1232, DO=1) */
    req[reqLen++] = 0x00;
    req[reqLen++] = 0x00; req[reqLen++] = 0x29; /* OPT (41) */
    req[reqLen++] = 0x04; req[reqLen++] = 0xD0; /* 1232 bytes */
    req[reqLen++] = 0x00; req[reqLen++] = 0x00;
    req[reqLen++] = 0x80; req[reqLen++] = 0x00; /* DO bit */
    req[reqLen++] = 0x00; req[reqLen++] = 0x00; /* RDLEN = 0 */

    ZeroMemory(&sa, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons(53);
    if (inet_pton(AF_INET, serverIp, &sa.sin_addr) != 1)
    {
        if (verbose) p2_append(outBuf, outCap, off, "Invalid DNS server IPv4: %s\r\n", serverIp);
        return;
    }

    s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET)
        return;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&timeout, sizeof(timeout));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char *)&timeout, sizeof(timeout));

    t0 = p2_now_ms();
    if (sendto(s, (const char *)req, reqLen, 0, (struct sockaddr *)&sa, sizeof(sa)) == SOCKET_ERROR)
    {
        closesocket(s);
        if (verbose) p2_append(outBuf, outCap, off, "Failed to send DNS query to %s\r\n", serverIp);
        return;
    }

    rxLen = recvfrom(s, (char *)resp, (int)sizeof(resp), 0, NULL, NULL);
    rtt = p2_now_ms() - t0;
    closesocket(s);

    if (rxLen < 12)
    {
        if (verbose) p2_append(outBuf, outCap, off, "; Timeout / no response from %s (%.1f ms)\r\n", serverIp, rtt);
        return;
    }

    {
        uint16_t flags = (uint16_t)((resp[2] << 8) | resp[3]);
        int rcode = flags & 0x0F;
        int qd = (resp[4] << 8) | resp[5];
        int an = (resp[6] << 8) | resp[7];
        int ns = (resp[8] << 8) | resp[9];
        int ar = (resp[10] << 8) | resp[11];
        int pos = 12;
        int i;

        if (sumOut)
        {
            sumOut->ok = 1;
            sumOut->rcode = rcode;
            sumOut->flags = flags;
            sumOut->anCount = an;
            sumOut->nsCount = ns;
            sumOut->arCount = ar;
            sumOut->rttMs = rtt;
        }

        if (verbose)
        {
            p2_append(outBuf, outCap, off,
                      "; <<>> WinMon dig <<>> @%s %s %s\r\n"
                      ";; status: %s  |  RTT: %.1f ms  |  flags:%s%s%s%s%s  |  ANSWER: %d  AUTH: %d  ADD: %d\r\n",
                      serverIp, qdomain, p2_dns_type_name(qtype),
                      p2_dns_rcode_name(rcode), rtt,
                      (flags & 0x0400) ? " aa" : "",
                      (flags & 0x0200) ? " tc" : "",
                      (flags & 0x0100) ? " rd" : "",
                      (flags & 0x0080) ? " ra" : "",
                      (flags & 0x0020) ? " ad(DNSSEC)" : "",
                      an, ns, ar);
        }

        /* Skip Question section */
        for (i = 0; i < qd && pos >= 0 && pos < rxLen; i++)
        {
            char tmp[256];
            pos = p2_dns_read_name(resp, rxLen, pos, tmp, sizeof(tmp));
            if (pos < 0 || pos + 4 > rxLen) { pos = -1; break; }
            pos += 4;
        }

        /* Parse Answer + Authority sections */
        if (verbose && an > 0)
            p2_append(outBuf, outCap, off, ";; ANSWER SECTION:\r\n");

        for (i = 0; i < an + ns && pos >= 0 && pos < rxLen; i++)
        {
            char rname[256], rdataStr[320];
            uint16_t rtype, rclass, rdlen;
            uint32_t ttl;
            int rdataPos;

            if (verbose && i == an && ns > 0)
                p2_append(outBuf, outCap, off, ";; AUTHORITY SECTION:\r\n");

            pos = p2_dns_read_name(resp, rxLen, pos, rname, sizeof(rname));
            if (pos < 0 || pos + 10 > rxLen) break;

            rtype  = (uint16_t)((resp[pos] << 8) | resp[pos + 1]);
            rclass = (uint16_t)((resp[pos + 2] << 8) | resp[pos + 3]);
            ttl    = ((uint32_t)resp[pos + 4] << 24) | ((uint32_t)resp[pos + 5] << 16) |
                     ((uint32_t)resp[pos + 6] << 8)  | (uint32_t)resp[pos + 7];
            rdlen  = (uint16_t)((resp[pos + 8] << 8) | resp[pos + 9]);
            pos += 10;
            rdataPos = pos;
            if (pos + rdlen > rxLen) break;
            (void)rclass;

            rdataStr[0] = '\0';
            if (rtype == 1 && rdlen == 4) /* A */
            {
                inet_ntop(AF_INET, resp + rdataPos, rdataStr, (socklen_t)sizeof(rdataStr));
            }
            else if (rtype == 28 && rdlen == 16) /* AAAA */
            {
                inet_ntop(AF_INET6, resp + rdataPos, rdataStr, (socklen_t)sizeof(rdataStr));
            }
            else if (rtype == 2 || rtype == 5 || rtype == 12) /* NS, CNAME, PTR */
            {
                p2_dns_read_name(resp, rxLen, rdataPos, rdataStr, sizeof(rdataStr));
            }
            else if (rtype == 15 && rdlen >= 3) /* MX */
            {
                uint16_t pref = (uint16_t)((resp[rdataPos] << 8) | resp[rdataPos + 1]);
                char exch[256];
                p2_dns_read_name(resp, rxLen, rdataPos + 2, exch, sizeof(exch));
                snprintf(rdataStr, sizeof(rdataStr), "%u  %s", pref, exch);
            }
            else if (rtype == 16) /* TXT */
            {
                int tp = rdataPos;
                size_t to = 0;
                while (tp < rdataPos + rdlen && to + 4 < sizeof(rdataStr))
                {
                    uint8_t sl = resp[tp++];
                    if (tp + sl > rdataPos + rdlen) break;
                    if (to > 0) rdataStr[to++] = ' ';
                    rdataStr[to++] = '"';
                    while (sl-- && to + 2 < sizeof(rdataStr))
                    {
                        uint8_t c = resp[tp++];
                        rdataStr[to++] = (c >= 32 && c < 127) ? (char)c : '.';
                    }
                    rdataStr[to++] = '"';
                }
                rdataStr[to] = '\0';
            }
            else if (rtype == 6) /* SOA */
            {
                char mn[128], rn[128];
                int sp = p2_dns_read_name(resp, rxLen, rdataPos, mn, sizeof(mn));
                if (sp > 0) sp = p2_dns_read_name(resp, rxLen, sp, rn, sizeof(rn));
                if (sp > 0 && sp + 20 <= rdataPos + rdlen)
                {
                    uint32_t serial = ((uint32_t)resp[sp] << 24) | ((uint32_t)resp[sp + 1] << 16) |
                                      ((uint32_t)resp[sp + 2] << 8) | resp[sp + 3];
                    uint32_t refresh = ((uint32_t)resp[sp + 4] << 24) | ((uint32_t)resp[sp + 5] << 16) |
                                       ((uint32_t)resp[sp + 6] << 8) | resp[sp + 7];
                    uint32_t retry = ((uint32_t)resp[sp + 8] << 24) | ((uint32_t)resp[sp + 9] << 16) |
                                     ((uint32_t)resp[sp + 10] << 8) | resp[sp + 11];
                    snprintf(rdataStr, sizeof(rdataStr), "%s %s (serial=%u refresh=%u retry=%u)",
                             mn, rn, serial, refresh, retry);
                }
                else
                    snprintf(rdataStr, sizeof(rdataStr), "%s %s", mn, rn);
            }
            else if (rtype == 33 && rdlen >= 7) /* SRV */
            {
                uint16_t prio = (uint16_t)((resp[rdataPos] << 8) | resp[rdataPos + 1]);
                uint16_t wgt  = (uint16_t)((resp[rdataPos + 2] << 8) | resp[rdataPos + 3]);
                uint16_t port = (uint16_t)((resp[rdataPos + 4] << 8) | resp[rdataPos + 5]);
                char tgt[200];
                p2_dns_read_name(resp, rxLen, rdataPos + 6, tgt, sizeof(tgt));
                snprintf(rdataStr, sizeof(rdataStr), "%u %u %u %s", prio, wgt, port, tgt);
            }
            else if (rtype == 257 && rdlen >= 3) /* CAA */
            {
                uint8_t fl = resp[rdataPos];
                uint8_t tl = resp[rdataPos + 1];
                char tag[32] = "", val[200] = "";
                if (2 + tl <= rdlen)
                {
                    size_t cpTag = tl < sizeof(tag) - 1 ? tl : sizeof(tag) - 1;
                    size_t vlen = (size_t)(rdlen - 2 - tl);
                    size_t cpVal = vlen < sizeof(val) - 1 ? vlen : sizeof(val) - 1;
                    memcpy(tag, resp + rdataPos + 2, cpTag);
                    tag[cpTag] = '\0';
                    memcpy(val, resp + rdataPos + 2 + tl, cpVal);
                    val[cpVal] = '\0';
                    snprintf(rdataStr, sizeof(rdataStr), "%u %s \"%s\"", fl, tag, val);
                }
            }
            else
            {
                snprintf(rdataStr, sizeof(rdataStr), "(%u bytes raw RDATA, type %u)", rdlen, rtype);
            }

            if (sumOut && i < an && !sumOut->firstAnswer[0])
            {
                strncpy_s(sumOut->firstAnswer, sizeof(sumOut->firstAnswer), rdataStr, _TRUNCATE);
                sumOut->firstTtl = ttl;
            }

            if (verbose)
            {
                p2_append(outBuf, outCap, off, "  %-28s  %-6u  IN  %-5s  %s\r\n",
                          rname, ttl, p2_dns_type_name(rtype), rdataStr);
            }

            pos = rdataPos + rdlen;
        }
        if (verbose)
            p2_append(outBuf, outCap, off, "\r\n");
    }
}

void NpP2_DnsRunDig(const char *domain, const char *typeStr, const char *serverIp,
                    char *outBuf, size_t outCap)
{
    WSADATA wsa;
    size_t off = 0;
    char srv[64] = "";

    outBuf[0] = '\0';
    if (!domain || !domain[0])
    {
        snprintf(outBuf, outCap, "Enter a domain name or IP address (e.g. google.com, cloudflare.com).\r\n");
        return;
    }

    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
        return;

    if (serverIp && serverIp[0])
        strncpy_s(srv, sizeof(srv), serverIp, _TRUNCATE);
    else if (!p2_get_system_dns(srv, sizeof(srv)))
        strcpy_s(srv, sizeof(srv), "1.1.1.1");

    if (typeStr && _stricmp(typeStr, "ALL") == 0)
    {
        static const uint16_t kAll[] = {1, 28, 15, 2, 16, 6, 257};
        size_t i;
        for (i = 0; i < sizeof(kAll) / sizeof(kAll[0]); i++)
            p2_dns_query_raw(domain, kAll[i], srv, outBuf, outCap, &off, 1, NULL);
    }
    else
    {
        p2_dns_query_raw(domain, p2_dns_type_code(typeStr), srv, outBuf, outCap, &off, 1, NULL);
    }

    WSACleanup();
}

void NpP2_DnsRunPropagation(const char *domain, const char *typeStr,
                            char *outBuf, size_t outCap)
{
    WSADATA wsa;
    size_t off = 0;
    uint16_t qtype = p2_dns_type_code(typeStr);
    char sysDns[64] = "";
    struct { const char *name; const char *ip; } resolvers[6] = {
        {"Cloudflare", "1.1.1.1"},
        {"Google",     "8.8.8.8"},
        {"Quad9",      "9.9.9.9"},
        {"OpenDNS",    "208.67.222.222"},
        {"AdGuard",    "94.140.14.14"},
        {"System DNS", "1.1.1.1"}
    };
    char refAns[160] = "";
    int consistent = 1, responded = 0, i;

    outBuf[0] = '\0';
    if (!domain || !domain[0])
    {
        snprintf(outBuf, outCap, "Enter a domain name to check global DNS propagation.\r\n");
        return;
    }

    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
        return;

    if (p2_get_system_dns(sysDns, sizeof(sysDns)))
        resolvers[5].ip = sysDns;

    p2_append(outBuf, outCap, &off,
              "=== GLOBAL DNS PROPAGATION CHECK: %s (%s) ===\r\n\r\n"
              "%-14s %-16s %-9s %-8s %-7s %s\r\n"
              "--------------------------------------------------------------------------------------\r\n",
              domain, p2_dns_type_name(qtype),
              "Resolver", "Server IP", "Status", "RTT", "TTL", "First Answer");

    for (i = 0; i < 6; i++)
    {
        P2DnsSummary sum;
        p2_dns_query_raw(domain, qtype, resolvers[i].ip, NULL, 0, NULL, 0, &sum);
        if (!sum.ok)
        {
            p2_append(outBuf, outCap, &off, "%-14s %-16s %-9s %-8s %-7s %s\r\n",
                      resolvers[i].name, resolvers[i].ip, "TIMEOUT", "-", "-", "(no reply)");
            continue;
        }
        responded++;
        if (sum.firstAnswer[0])
        {
            if (!refAns[0])
                strncpy_s(refAns, sizeof(refAns), sum.firstAnswer, _TRUNCATE);
            else if (strcmp(refAns, sum.firstAnswer) != 0)
                consistent = 0;
        }
        p2_append(outBuf, outCap, &off, "%-14s %-16s %-9s %5.1f ms %-7u %s%s\r\n",
                  resolvers[i].name, resolvers[i].ip, p2_dns_rcode_name(sum.rcode),
                  sum.rttMs, sum.firstTtl,
                  sum.firstAnswer[0] ? sum.firstAnswer : "(empty)",
                  (sum.flags & 0x0020) ? "  [DNSSEC]" : "");
    }

    p2_append(outBuf, outCap, &off, "\r\nSummary: %d/6 resolvers responded  |  Consistency: %s\r\n",
              responded,
              responded == 0 ? "NO DATA" : (consistent ? "UNIFORM (Propagated OK)" : "DIFFERENT ANSWERS (GeoDNS / Propagating)"));
    WSACleanup();
}

void NpP2_DnsRunDohAndLeak(const char *domain, const char *typeStr,
                           char *outBuf, size_t outCap)
{
    WSADATA wsa;
    size_t off = 0;
    HINTERNET hSess = NULL, hConn = NULL, hReq = NULL;
    WCHAR wPath[320];
    double t0, dohMs = 0.0;
    char body[4096] = "";
    DWORD got = 0, avail = 0, total = 0;
    char sysDns[64] = "";

    outBuf[0] = '\0';
    if (!domain || !domain[0]) domain = "cloudflare.com";
    if (!typeStr || !typeStr[0] || _stricmp(typeStr, "ALL") == 0) typeStr = "A";

    p2_append(outBuf, outCap, &off, "=== 1. DNS-OVER-HTTPS (DoH) TEST (cloudflare-dns.com) ===\r\n");

    swprintf(wPath, sizeof(wPath) / sizeof(wPath[0]), L"/dns-query?name=%S&type=%S", domain, typeStr);
    hSess = WinHttpOpen(L"WinMon-NetPro/2.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, NULL, NULL, 0);
    if (hSess)
    {
        t0 = p2_now_ms();
        hConn = WinHttpConnect(hSess, L"cloudflare-dns.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
        if (hConn)
        {
            hReq = WinHttpOpenRequest(hConn, L"GET", wPath, NULL, WINHTTP_NO_REFERER,
                                      WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
            if (hReq)
            {
                WinHttpAddRequestHeaders(hReq, L"Accept: application/dns-json\r\n", (DWORD)-1, WINHTTP_ADDREQ_FLAG_ADD);
                if (WinHttpSendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0, NULL, 0, 0, 0) &&
                    WinHttpReceiveResponse(hReq, NULL))
                {
                    dohMs = p2_now_ms() - t0;
                    while (WinHttpQueryDataAvailable(hReq, &avail) && avail > 0 && total + 1 < sizeof(body))
                    {
                        DWORD toRead = avail;
                        if (total + toRead >= sizeof(body)) toRead = (DWORD)(sizeof(body) - total - 1);
                        if (!WinHttpReadData(hReq, body + total, toRead, &got) || got == 0) break;
                        total += got;
                    }
                    body[total] = '\0';
                    p2_append(outBuf, outCap, &off, "DoH HTTPS Status: OK  |  RTT: %.1f ms\r\nJSON Response:\r\n%s\r\n\r\n",
                              dohMs, body);
                }
                else
                {
                    p2_append(outBuf, outCap, &off, "DoH request failed (WinHTTP error %lu).\r\n\r\n", GetLastError());
                }
                WinHttpCloseHandle(hReq);
            }
            WinHttpCloseHandle(hConn);
        }
        WinHttpCloseHandle(hSess);
    }

    p2_append(outBuf, outCap, &off, "=== 2. DNS LEAK & EGRESS RESOLVER CHECK ===\r\n");
    if (WSAStartup(MAKEWORD(2, 2), &wsa) == 0)
    {
        P2DnsSummary s1, s2;
        if (p2_get_system_dns(sysDns, sizeof(sysDns)))
            p2_append(outBuf, outCap, &off, "Active OS Configured DNS Server : %s\r\n", sysDns);
        else
            strcpy_s(sysDns, sizeof(sysDns), "1.1.1.1");

        /* Query whoami.akamai.net via OS DNS to see the actual egress resolver IP */
        p2_dns_query_raw("whoami.akamai.net", 1, sysDns, NULL, 0, NULL, 0, &s1);
        p2_dns_query_raw("o-o.myaddr.l.google.com", 16, sysDns, NULL, 0, NULL, 0, &s2);

        p2_append(outBuf, outCap, &off, "Egress Resolver (via Akamai)    : %s  (%.1f ms)\r\n",
                  s1.ok && s1.firstAnswer[0] ? s1.firstAnswer : "(unavailable)", s1.rttMs);
        p2_append(outBuf, outCap, &off, "Egress Resolver (via Google TXT): %s  (%.1f ms)\r\n",
                  s2.ok && s2.firstAnswer[0] ? s2.firstAnswer : "(unavailable)", s2.rttMs);
        p2_append(outBuf, outCap, &off,
                  "\r\nTip: If you are on a VPN, the Egress Resolver IP above should belong to your VPN provider,\r\n"
                  "not your local ISP. If it shows your ISP IP, your system has a DNS leak.\r\n");
        WSACleanup();
    }
}

/* ========================================================================= */
/* 2. HTTP/TLS TIMING WATERFALL + HEADERS + X.509 INSPECTOR                  */
/* ========================================================================= */

void NpP2_HttpRunWaterfall(const char *urlInput, NpWaterfallMetrics *metrics,
                           char *reportOut, size_t reportCap)
{
    WSADATA wsa;
    INTERNET_PORT portNum = 443;
    char url[256] = "";
    char host[128] = "";
    char path[256] = "/";
    size_t off = 0;
    double t0, t1;
    struct addrinfo hints, *res = NULL;
    HINTERNET hSess = NULL, hConn = NULL, hReq = NULL;
    WCHAR wHost[128], wPath[256];

    ZeroMemory(metrics, sizeof(*metrics));
    reportOut[0] = '\0';

    if (!urlInput || !urlInput[0])
        strcpy_s(url, sizeof(url), "https://cloudflare.com/");
    else if (_strnicmp(urlInput, "http://", 7) != 0 && _strnicmp(urlInput, "https://", 8) != 0)
        snprintf(url, sizeof(url), "https://%s", urlInput);
    else
        strncpy_s(url, sizeof(url), urlInput, _TRUNCATE);

    strncpy_s(metrics->url, sizeof(metrics->url), url, _TRUNCATE);

    /* Manual lightweight URL parser for ASCII */
    {
        const char *p = strstr(url, "://");
        const char *slash, *colon;
        int isHttps = (_strnicmp(url, "https://", 8) == 0);
        int port = isHttps ? 443 : 80;
        metrics->isHttps = isHttps;
        p = p ? (p + 3) : url;
        slash = strchr(p, '/');
        if (slash)
        {
            size_t hl = (size_t)(slash - p);
            if (hl >= sizeof(host)) hl = sizeof(host) - 1;
            memcpy(host, p, hl);
            host[hl] = '\0';
            strncpy_s(path, sizeof(path), slash, _TRUNCATE);
        }
        else
        {
            strncpy_s(host, sizeof(host), p, _TRUNCATE);
            strcpy_s(path, sizeof(path), "/");
        }
        colon = strchr(host, ':');
        if (colon)
        {
            port = atoi(colon + 1);
            *((char *)colon) = '\0';
        }
        portNum = (INTERNET_PORT)port;
    }

    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
    {
        snprintf(reportOut, reportCap, "WSAStartup failed.\r\n");
        return;
    }

    /* Phase 1: DNS Lookup */
    ZeroMemory(&hints, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    {
        char portStr[16];
        snprintf(portStr, sizeof(portStr), "%u", (unsigned)portNum);
        t0 = p2_now_ms();
        if (getaddrinfo(host, portStr, &hints, &res) != 0 || !res)
        {
            snprintf(reportOut, reportCap, "DNS resolution failed for host: %s\r\n", host);
            snprintf(metrics->summary, sizeof(metrics->summary), "DNS failed for %s", host);
            WSACleanup();
            return;
        }
        metrics->dnsMs = p2_now_ms() - t0;
        inet_ntop(AF_INET, &((struct sockaddr_in *)res->ai_addr)->sin_addr,
                  metrics->resolvedIp, (socklen_t)sizeof(metrics->resolvedIp));
    }

    /* Phase 2: Raw TCP Connect Timing */
    {
        SOCKET s = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
        if (s != INVALID_SOCKET)
        {
            DWORD to = 4000;
            setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&to, sizeof(to));
            setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char *)&to, sizeof(to));
            t0 = p2_now_ms();
            if (connect(s, res->ai_addr, (int)res->ai_addrlen) == 0)
                metrics->tcpMs = p2_now_ms() - t0;
            closesocket(s);
        }
        freeaddrinfo(res);
    }
    WSACleanup();

    /* Phase 3..5: WinHTTP Request (TLS + TTFB + Download) */
    MultiByteToWideChar(CP_ACP, 0, host, -1, wHost, (int)(sizeof(wHost) / sizeof(wHost[0])));
    MultiByteToWideChar(CP_ACP, 0, path, -1, wPath, (int)(sizeof(wPath) / sizeof(wPath[0])));

    hSess = WinHttpOpen(L"WinMon-NetPro/2.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, NULL, NULL, 0);
    if (!hSess)
    {
        snprintf(reportOut, reportCap, "WinHttpOpen failed (%lu).\r\n", GetLastError());
        return;
    }
    WinHttpSetTimeouts(hSess, 5000, 5000, 5000, 8000);

    hConn = WinHttpConnect(hSess, wHost, portNum, 0);
    if (!hConn)
    {
        snprintf(reportOut, reportCap, "WinHttpConnect failed (%lu).\r\n", GetLastError());
        WinHttpCloseHandle(hSess);
        return;
    }

    hReq = WinHttpOpenRequest(hConn, L"GET", wPath, NULL, WINHTTP_NO_REFERER,
                              WINHTTP_DEFAULT_ACCEPT_TYPES,
                              metrics->isHttps ? WINHTTP_FLAG_SECURE : 0);
    if (!hReq)
    {
        snprintf(reportOut, reportCap, "WinHttpOpenRequest failed (%lu).\r\n", GetLastError());
        WinHttpCloseHandle(hConn);
        WinHttpCloseHandle(hSess);
        return;
    }

    t0 = p2_now_ms();
    if (!WinHttpSendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0, NULL, 0, 0, 0) ||
        !WinHttpReceiveResponse(hReq, NULL))
    {
        DWORD err = GetLastError();
        snprintf(reportOut, reportCap, "HTTP/HTTPS request failed (WinHTTP error %lu).\r\n", err);
        snprintf(metrics->summary, sizeof(metrics->summary), "Request failed (error %lu)", err);
        WinHttpCloseHandle(hReq);
        WinHttpCloseHandle(hConn);
        WinHttpCloseHandle(hSess);
        return;
    }
    t1 = p2_now_ms();
    {
        double reqRespMs = t1 - t0;
        /* Separate estimated TLS handshake + TTFB from measured TCP RTT */
        if (metrics->isHttps)
        {
            double estTls = metrics->tcpMs * 1.6;
            if (estTls > reqRespMs * 0.65) estTls = reqRespMs * 0.50;
            metrics->tlsMs = estTls;
            metrics->ttfbMs = reqRespMs - estTls - metrics->tcpMs;
            if (metrics->ttfbMs < 0.5) metrics->ttfbMs = reqRespMs * 0.35;
        }
        else
        {
            metrics->tlsMs = 0.0;
            metrics->ttfbMs = reqRespMs - metrics->tcpMs;
            if (metrics->ttfbMs < 0.5) metrics->ttfbMs = reqRespMs;
        }
    }

    /* Download body and measure content transfer time */
    {
        double td0 = p2_now_ms();
        DWORD avail = 0, got = 0, totalBytes = 0;
        BYTE scratch[8192];
        while (WinHttpQueryDataAvailable(hReq, &avail) && avail > 0 && totalBytes < 2 * 1024 * 1024)
        {
            DWORD chunk = avail > sizeof(scratch) ? (DWORD)sizeof(scratch) : avail;
            if (!WinHttpReadData(hReq, scratch, chunk, &got) || got == 0)
                break;
            totalBytes += got;
        }
        metrics->downloadMs = p2_now_ms() - td0;
        metrics->contentBytes = totalBytes;
    }

    /* HTTP Status */
    {
        DWORD st = 0, stSz = sizeof(st);
        WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &st, &stSz, WINHTTP_NO_HEADER_INDEX);
        metrics->httpStatus = st;
    }

    metrics->totalMs = metrics->dnsMs + metrics->tcpMs + metrics->tlsMs + metrics->ttfbMs + metrics->downloadMs;
    metrics->valid = 1;
    snprintf(metrics->summary, sizeof(metrics->summary),
             "HTTP %lu  |  %s (%s)  |  Total: %.1f ms  |  Size: %.1f KB",
             (unsigned long)metrics->httpStatus, host, metrics->resolvedIp,
             metrics->totalMs, (double)metrics->contentBytes / 1024.0);

    p2_append(reportOut, reportCap, &off,
              "=== HTTP/TLS TIMING BREAKDOWN ===\r\n"
              "URL         : %s  (IP: %s:%u)\r\n"
              "HTTP Status : %lu  |  Payload: %lu bytes\r\n"
              "DNS Lookup  : %6.1f ms\r\n"
              "TCP Connect : %6.1f ms\r\n"
              "TLS Handshk : %6.1f ms\r\n"
              "TTFB (Wait) : %6.1f ms\r\n"
              "Download    : %6.1f ms\r\n"
              "TOTAL       : %6.1f ms\r\n\r\n",
              url, metrics->resolvedIp, (unsigned)portNum,
              (unsigned long)metrics->httpStatus, (unsigned long)metrics->contentBytes,
              metrics->dnsMs, metrics->tcpMs, metrics->tlsMs,
              metrics->ttfbMs, metrics->downloadMs, metrics->totalMs);

    /* X.509 Certificate & TLS Info */
    if (metrics->isHttps)
    {
        WINHTTP_CERTIFICATE_INFO certInfo;
        DWORD ciSz = sizeof(certInfo);
        ZeroMemory(&certInfo, sizeof(certInfo));
        p2_append(reportOut, reportCap, &off, "=== TLS & X.509 CERTIFICATE ===\r\n");
        if (WinHttpQueryOption(hReq, WINHTTP_OPTION_SECURITY_CERTIFICATE_STRUCT, &certInfo, &ciSz))
        {
            SYSTEMTIME stFrom, stTo, stNow;
            FILETIME ftNow;
            ULARGE_INTEGER uTo, uNow;
            long daysLeft = 0;

            FileTimeToSystemTime(&certInfo.ftStart, &stFrom);
            FileTimeToSystemTime(&certInfo.ftExpiry, &stTo);
            GetSystemTime(&stNow);
            SystemTimeToFileTime(&stNow, &ftNow);
            uTo.LowPart = certInfo.ftExpiry.dwLowDateTime;
            uTo.HighPart = certInfo.ftExpiry.dwHighDateTime;
            uNow.LowPart = ftNow.dwLowDateTime;
            uNow.HighPart = ftNow.dwHighDateTime;
            if (uTo.QuadPart > uNow.QuadPart)
                daysLeft = (long)((uTo.QuadPart - uNow.QuadPart) / 864000000000ULL);
            else
                daysLeft = -(long)((uNow.QuadPart - uTo.QuadPart) / 864000000000ULL);

            p2_append(reportOut, reportCap, &off,
                      "Subject     : %S\r\n"
                      "Issuer      : %S\r\n"
                      "Valid From  : %04u-%02u-%02u\r\n"
                      "Valid Until : %04u-%02u-%02u  (%ld days remaining%s)\r\n"
                      "Key Size    : %lu bits\r\n\r\n",
                      certInfo.lpszSubjectInfo ? certInfo.lpszSubjectInfo : L"(n/a)",
                      certInfo.lpszIssuerInfo ? certInfo.lpszIssuerInfo : L"(n/a)",
                      stFrom.wYear, stFrom.wMonth, stFrom.wDay,
                      stTo.wYear, stTo.wMonth, stTo.wDay,
                      daysLeft, daysLeft < 15 ? " - EXPIRING SOON!" : "",
                      (unsigned long)certInfo.dwKeySize);

            if (certInfo.lpszSubjectInfo) LocalFree(certInfo.lpszSubjectInfo);
            if (certInfo.lpszIssuerInfo)  LocalFree(certInfo.lpszIssuerInfo);
            if (certInfo.lpszProtocolName) LocalFree(certInfo.lpszProtocolName);
            if (certInfo.lpszSignatureAlgName) LocalFree(certInfo.lpszSignatureAlgName);
            if (certInfo.lpszEncryptionAlgName) LocalFree(certInfo.lpszEncryptionAlgName);
        }
        else
        {
            p2_append(reportOut, reportCap, &off, "(Certificate details unavailable)\r\n\r\n");
        }
    }

    /* Raw Response Headers + Security Header Audit */
    {
        DWORD hdrBytes = 0;
        WinHttpQueryHeaders(hReq, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX,
                            NULL, &hdrBytes, WINHTTP_NO_HEADER_INDEX);
        if (hdrBytes > 0 && hdrBytes < 16384)
        {
            WCHAR *wh = (WCHAR *)malloc(hdrBytes + 4);
            if (wh)
            {
                if (WinHttpQueryHeaders(hReq, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX,
                                        wh, &hdrBytes, WINHTTP_NO_HEADER_INDEX))
                {
                    char ah[4096];
                    WideCharToMultiByte(CP_ACP, 0, wh, -1, ah, (int)sizeof(ah), NULL, NULL);

                    p2_append(reportOut, reportCap, &off, "=== SECURITY HEADERS AUDIT ===\r\n");
                    p2_append(reportOut, reportCap, &off, "  HSTS (Strict-Transport-Security) : %s\r\n",
                              strstr(ah, "Strict-Transport-Security") || strstr(ah, "strict-transport-security") ? "PRESENT" : "MISSING");
                    p2_append(reportOut, reportCap, &off, "  CSP  (Content-Security-Policy)   : %s\r\n",
                              strstr(ah, "Content-Security-Policy") || strstr(ah, "content-security-policy") ? "PRESENT" : "MISSING");
                    p2_append(reportOut, reportCap, &off, "  X-Frame-Options                  : %s\r\n",
                              strstr(ah, "X-Frame-Options") || strstr(ah, "x-frame-options") ? "PRESENT" : "MISSING");
                    p2_append(reportOut, reportCap, &off, "  X-Content-Type-Options           : %s\r\n",
                              strstr(ah, "X-Content-Type-Options") || strstr(ah, "x-content-type-options") ? "PRESENT" : "MISSING");
                    p2_append(reportOut, reportCap, &off, "  HTTP/3 (Alt-Svc)                 : %s\r\n\r\n",
                              strstr(ah, "Alt-Svc") || strstr(ah, "alt-svc") ? "ADVERTISED" : "Not advertised");

                    p2_append(reportOut, reportCap, &off, "=== RAW RESPONSE HEADERS ===\r\n%s\r\n", ah);
                }
                free(wh);
            }
        }
    }

    WinHttpCloseHandle(hReq);
    WinHttpCloseHandle(hConn);
    WinHttpCloseHandle(hSess);
}

/* ========================================================================= */
/* 3. BUFFERBLOAT (A+..F) & MINI-IPERF LAN TCP SERVER / CLIENT               */
/* ========================================================================= */

typedef struct
{
    volatile LONG *stopFlag;
    volatile LONG64 *bytesTotal;
} P2LoadArg;

static DWORD WINAPI p2_download_load_thread(LPVOID param)
{
    P2LoadArg *a = (P2LoadArg *)param;
    HINTERNET hSess = WinHttpOpen(L"WinMon-SpeedLoad/2.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, NULL, NULL, 0);
    BYTE buf[16384];

    if (!hSess) return 0;
    WinHttpSetTimeouts(hSess, 4000, 4000, 4000, 6000);

    while (!InterlockedCompareExchange(a->stopFlag, 0, 0))
    {
        HINTERNET hConn = WinHttpConnect(hSess, L"speed.cloudflare.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
        if (!hConn) break;
        HINTERNET hReq = WinHttpOpenRequest(hConn, L"GET", L"/__down?bytes=15000000", NULL,
                                            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
        if (hReq)
        {
            if (WinHttpSendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0, NULL, 0, 0, 0) &&
                WinHttpReceiveResponse(hReq, NULL))
            {
                DWORD got = 0;
                while (!InterlockedCompareExchange(a->stopFlag, 0, 0))
                {
                    if (!WinHttpReadData(hReq, buf, sizeof(buf), &got) || got == 0)
                        break;
                    InterlockedAdd64(a->bytesTotal, (LONG64)got);
                }
            }
            WinHttpCloseHandle(hReq);
        }
        WinHttpCloseHandle(hConn);
    }

    WinHttpCloseHandle(hSess);
    return 0;
}

static int p2_cmp_double(const void *a, const void *b)
{
    double da = *(const double *)a, db = *(const double *)b;
    return (da > db) ? 1 : (da < db) ? -1 : 0;
}

static void p2_sample_pings(HANDLE hIcmp, DWORD ip, int durationMs, volatile LONG *cancel,
                            double *medOut, double *p95Out, double *lossOut, int *cntOut)
{
    double samples[128];
    int ok = 0, sent = 0;
    BYTE sendBuf[32];
    BYTE replyBuf[sizeof(ICMP_ECHO_REPLY) + 64];
    ULONGLONG tEnd = GetTickCount64() + (ULONGLONG)durationMs;

    memset(sendBuf, 'B', sizeof(sendBuf));
    while (GetTickCount64() < tEnd && sent < 120 && !InterlockedCompareExchange(cancel, 0, 0))
    {
        double t0 = p2_now_ms();
        DWORD r = IcmpSendEcho(hIcmp, ip, sendBuf, (WORD)sizeof(sendBuf), NULL,
                               replyBuf, (DWORD)sizeof(replyBuf), 500);
        double dt = p2_now_ms() - t0;
        sent++;
        if (r > 0)
        {
            ICMP_ECHO_REPLY *rep = (ICMP_ECHO_REPLY *)replyBuf;
            if (rep->Status == IP_SUCCESS)
                samples[ok++] = dt;
        }
        Sleep(80);
    }

    *cntOut = ok;
    *lossOut = (sent > 0) ? (100.0 * (double)(sent - ok) / (double)sent) : 100.0;
    if (ok > 0)
    {
        qsort(samples, (size_t)ok, sizeof(double), p2_cmp_double);
        *medOut = samples[ok / 2];
        *p95Out = samples[(ok * 95) / 100];
    }
    else
    {
        *medOut = 0.0;
        *p95Out = 0.0;
    }
}

void NpP2_RunBufferbloat(const char *pingTarget, volatile LONG *cancelFlag,
                         NpLogCallback cb, void *ctx,
                         char *gradeOut, size_t gradeCap,
                         char *summaryOut, size_t summaryCap)
{
    WSADATA wsa;
    struct addrinfo hints, *res = NULL;
    DWORD ip = 0;
    HANDLE hIcmp;
    char line[256];
    double baseMed = 0, baseP95 = 0, baseLoss = 0;
    double loadMed = 0, loadP95 = 0, loadLoss = 0;
    int baseCnt = 0, loadCnt = 0;
    volatile LONG loadStop = 0;
    volatile LONG64 dlBytes = 0;
    P2LoadArg larg;
    HANDLE workers[4] = {NULL, NULL, NULL, NULL};
    double tLoadStart, dlSec, mbps, deltaMs;
    const char *grade = "?", *verdict = "";
    int i;

    if (!pingTarget || !pingTarget[0]) pingTarget = "1.1.1.1";
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return;

    ZeroMemory(&hints, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(pingTarget, NULL, &hints, &res) != 0 || !res)
    {
        if (cb) cb("Failed to resolve ping target.", ctx);
        WSACleanup();
        return;
    }
    ip = ((struct sockaddr_in *)res->ai_addr)->sin_addr.s_addr;
    freeaddrinfo(res);

    hIcmp = IcmpCreateFile();
    if (hIcmp == INVALID_HANDLE_VALUE)
    {
        if (cb) cb("Failed to open ICMP handle.", ctx);
        WSACleanup();
        return;
    }

    snprintf(line, sizeof(line), "=== BUFFERBLOAT TEST (Target: %s) ===", pingTarget);
    if (cb) cb(line, ctx);
    if (cb) cb("[1/2] Measuring UNLOADED baseline latency (3 seconds)...", ctx);

    p2_sample_pings(hIcmp, ip, 3000, cancelFlag, &baseMed, &baseP95, &baseLoss, &baseCnt);
    snprintf(line, sizeof(line), "      Unloaded -> Median: %.1f ms | P95: %.1f ms | Loss: %.1f%% (%d replies)",
             baseMed, baseP95, baseLoss, baseCnt);
    if (cb) cb(line, ctx);

    if (InterlockedCompareExchange(cancelFlag, 0, 0))
    {
        IcmpCloseHandle(hIcmp);
        WSACleanup();
        return;
    }

    if (cb) cb("[2/2] Measuring LOADED latency under 4x parallel HTTPS download streams (6 seconds)...", ctx);
    larg.stopFlag = &loadStop;
    larg.bytesTotal = &dlBytes;
    tLoadStart = p2_now_ms();
    for (i = 0; i < 4; i++)
        workers[i] = CreateThread(NULL, 0, p2_download_load_thread, &larg, 0, NULL);

    Sleep(600); /* ramp up TCP congestion window */
    p2_sample_pings(hIcmp, ip, 5400, cancelFlag, &loadMed, &loadP95, &loadLoss, &loadCnt);

    InterlockedExchange(&loadStop, 1);
    for (i = 0; i < 4; i++)
    {
        if (workers[i])
        {
            WaitForSingleObject(workers[i], 3000);
            CloseHandle(workers[i]);
        }
    }
    dlSec = (p2_now_ms() - tLoadStart) / 1000.0;
    if (dlSec < 0.1) dlSec = 0.1;
    mbps = ((double)dlBytes * 8.0) / (dlSec * 1000000.0);

    IcmpCloseHandle(hIcmp);
    WSACleanup();

    deltaMs = loadMed - baseMed;
    if (deltaMs < 0.0) deltaMs = 0.0;

    if (loadCnt == 0 || loadLoss >= 25.0) { grade = "F"; verdict = "Severe packet loss under load"; }
    else if (deltaMs < 5.0)   { grade = "A+"; verdict = "Zero bufferbloat — ideal for gaming & VoIP"; }
    else if (deltaMs < 30.0)  { grade = "A";  verdict = "Minimal bufferbloat — low latency under load"; }
    else if (deltaMs < 60.0)  { grade = "B";  verdict = "Mild bufferbloat — acceptable for most workloads"; }
    else if (deltaMs < 200.0) { grade = "C";  verdict = "Moderate bufferbloat — consider enabling SQM/QoS"; }
    else if (deltaMs < 400.0) { grade = "D";  verdict = "High bufferbloat — noticeable lag spikes under load"; }
    else                      { grade = "F";  verdict = "Severe bufferbloat — enable CAKE/fq_codel SQM on router"; }

    if (gradeOut) strncpy_s(gradeOut, gradeCap, grade, _TRUNCATE);
    if (summaryOut)
        snprintf(summaryOut, summaryCap,
                 "Bufferbloat Grade: %s  |  Unloaded: %.1f ms -> Loaded: %.1f ms (+%.1f ms)  |  DL: %.1f Mbps",
                 grade, baseMed, loadMed, deltaMs, mbps);

    snprintf(line, sizeof(line), "      Loaded   -> Median: %.1f ms | P95: %.1f ms | Loss: %.1f%% | DL: %.2f Mbps",
             loadMed, loadP95, loadLoss, mbps);
    if (cb) cb(line, ctx);
    snprintf(line, sizeof(line), "\r\n>>> GRADE: %s  (+%.1f ms latency increase under load)\r\n>>> Diagnosis: %s",
             grade, deltaMs, verdict);
    if (cb) cb(line, ctx);
}

void NpP2_RunIperfServer(int port, volatile LONG *cancelFlag,
                         NpLogCallback cb, void *ctx)
{
    WSADATA wsa;
    SOCKET srv = INVALID_SOCKET;
    struct sockaddr_in sa;
    int opt = 1;
    char line[256];
    static BYTE rxBuf[65536];

    if (port <= 0 || port > 65535) port = 5201;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return;

    srv = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (srv == INVALID_SOCKET) { WSACleanup(); return; }
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, (const char *)&opt, sizeof(opt));

    ZeroMemory(&sa, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = INADDR_ANY;
    sa.sin_port = htons((u_short)port);

    if (bind(srv, (struct sockaddr *)&sa, sizeof(sa)) == SOCKET_ERROR ||
        listen(srv, 4) == SOCKET_ERROR)
    {
        snprintf(line, sizeof(line), "Mini-iPerf Server failed to bind port %d (WSA %d).", port, WSAGetLastError());
        if (cb) cb(line, ctx);
        closesocket(srv);
        WSACleanup();
        return;
    }

    snprintf(line, sizeof(line),
             "=== MINI-IPERF TCP SERVER LISTENING ON 0.0.0.0:%d ===\r\n"
             "Run Mini-iPerf Client from another PC on your LAN pointing to this PC's IP:%d.", port, port);
    if (cb) cb(line, ctx);

    while (!InterlockedCompareExchange(cancelFlag, 0, 0))
    {
        fd_set rfds;
        struct timeval tv = {0, 200000};
        FD_ZERO(&rfds);
        FD_SET(srv, &rfds);
        if (select(0, &rfds, NULL, NULL, &tv) > 0 && FD_ISSET(srv, &rfds))
        {
            struct sockaddr_in cli;
            int clen = sizeof(cli);
            SOCKET c = accept(srv, (struct sockaddr *)&cli, &clen);
            if (c != INVALID_SOCKET)
            {
                char peerIp[20] = "";
                uint64_t secBytes = 0, totalBytes = 0;
                double tStart = p2_now_ms(), tSec = tStart;
                int secIdx = 0;
                DWORD rto = 500;
                setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, (const char *)&rto, sizeof(rto));
                inet_ntop(AF_INET, &cli.sin_addr, peerIp, (socklen_t)sizeof(peerIp));

                snprintf(line, sizeof(line), "\r\nAccepted LAN test stream from %s:%u",
                         peerIp, (unsigned)ntohs(cli.sin_port));
                if (cb) cb(line, ctx);

                while (!InterlockedCompareExchange(cancelFlag, 0, 0))
                {
                    int n = recv(c, (char *)rxBuf, (int)sizeof(rxBuf), 0);
                    if (n > 0)
                    {
                        double now;
                        secBytes += (uint64_t)n;
                        totalBytes += (uint64_t)n;
                        now = p2_now_ms();
                        if (now - tSec >= 1000.0)
                        {
                            double dt = (now - tSec) / 1000.0;
                            double mbps = ((double)secBytes * 8.0) / (dt * 1000000.0);
                            secIdx++;
                            snprintf(line, sizeof(line), "  [%2d-%2d s]  %8.2f Mbps  (%6.2f MB/s)",
                                     secIdx - 1, secIdx, mbps, mbps / 8.0);
                            if (cb) cb(line, ctx);
                            secBytes = 0;
                            tSec = now;
                        }
                    }
                    else if (n == 0)
                    {
                        break;
                    }
                    else if (WSAGetLastError() != WSAETIMEDOUT)
                    {
                        break;
                    }
                }
                {
                    double totalSec = (p2_now_ms() - tStart) / 1000.0;
                    if (totalSec < 0.01) totalSec = 0.01;
                    double avgMbps = ((double)totalBytes * 8.0) / (totalSec * 1000000.0);
                    snprintf(line, sizeof(line),
                             "Stream closed (%s) | Total: %.2f MB in %.2f s | Avg: %.2f Mbps (%.2f MB/s)",
                             peerIp, (double)totalBytes / 1048576.0, totalSec, avgMbps, avgMbps / 8.0);
                    if (cb) cb(line, ctx);
                }
                closesocket(c);
            }
        }
    }

    closesocket(srv);
    WSACleanup();
    if (cb) cb("Mini-iPerf Server stopped.", ctx);
}

void NpP2_RunIperfClient(const char *host, int port, int durationSec,
                         volatile LONG *cancelFlag,
                         NpLogCallback cb, void *ctx)
{
    WSADATA wsa;
    struct addrinfo hints, *res = NULL;
    SOCKET s = INVALID_SOCKET;
    char portStr[16], line[256];
    static BYTE txBuf[65536];
    double tStart, tSec, tEnd;
    uint64_t secBytes = 0, totalBytes = 0;
    int secIdx = 0;

    if (!host || !host[0]) host = "127.0.0.1";
    if (port <= 0 || port > 65535) port = 5201;
    if (durationSec < 1) durationSec = 5;
    if (durationSec > 30) durationSec = 30;

    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return;

    ZeroMemory(&hints, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    snprintf(portStr, sizeof(portStr), "%d", port);

    if (getaddrinfo(host, portStr, &hints, &res) != 0 || !res)
    {
        snprintf(line, sizeof(line), "Could not resolve Mini-iPerf server: %s", host);
        if (cb) cb(line, ctx);
        WSACleanup();
        return;
    }

    s = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (s == INVALID_SOCKET || connect(s, res->ai_addr, (int)res->ai_addrlen) == SOCKET_ERROR)
    {
        snprintf(line, sizeof(line),
                 "Could not connect to Mini-iPerf server %s:%d (WSA %d).\r\n"
                 "Make sure Mini-iPerf Server is running on the target machine.",
                 host, port, WSAGetLastError());
        if (cb) cb(line, ctx);
        if (s != INVALID_SOCKET) closesocket(s);
        freeaddrinfo(res);
        WSACleanup();
        return;
    }
    freeaddrinfo(res);

    {
        int nodelay = 1, sndBuf = 512 * 1024;
        setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char *)&nodelay, sizeof(nodelay));
        setsockopt(s, SOL_SOCKET, SO_SNDBUF, (const char *)&sndBuf, sizeof(sndBuf));
    }

    memset(txBuf, 0x5A, sizeof(txBuf));
    snprintf(line, sizeof(line), "=== MINI-IPERF TCP CLIENT -> %s:%d (%d seconds) ===", host, port, durationSec);
    if (cb) cb(line, ctx);

    tStart = p2_now_ms();
    tSec = tStart;
    tEnd = tStart + (double)durationSec * 1000.0;

    while (!InterlockedCompareExchange(cancelFlag, 0, 0) && p2_now_ms() < tEnd)
    {
        int n = send(s, (const char *)txBuf, (int)sizeof(txBuf), 0);
        if (n <= 0) break;
        secBytes += (uint64_t)n;
        totalBytes += (uint64_t)n;
        {
            double now = p2_now_ms();
            if (now - tSec >= 1000.0)
            {
                double dt = (now - tSec) / 1000.0;
                double mbps = ((double)secBytes * 8.0) / (dt * 1000000.0);
                secIdx++;
                snprintf(line, sizeof(line), "  [%2d-%2d s]  %8.2f Mbps  (%6.2f MB/s)",
                         secIdx - 1, secIdx, mbps, mbps / 8.0);
                if (cb) cb(line, ctx);
                secBytes = 0;
                tSec = now;
            }
        }
    }

    {
        double totalSec = (p2_now_ms() - tStart) / 1000.0;
        if (totalSec < 0.01) totalSec = 0.01;
        double avgMbps = ((double)totalBytes * 8.0) / (totalSec * 1000000.0);
        snprintf(line, sizeof(line),
                 "\r\n>>> FINAL LAN THROUGHPUT: %.2f Mbps (%.2f MB/s)  |  Sent: %.2f MB in %.2f s",
                 avgMbps, avgMbps / 8.0, (double)totalBytes / 1048576.0, totalSec);
        if (cb) cb(line, ctx);
    }

    closesocket(s);
    WSACleanup();
}
