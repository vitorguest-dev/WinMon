#ifndef WINMON_23_NETPRO_PHASE2_H
#define WINMON_23_NETPRO_PHASE2_H

#include <stdint.h>

/* ========================================================================= */
/* 23_netpro_phase2.h — Phase 2 Engines for WinMon NetPro Suite              */
/*   - DNS Pro (Wire-protocol dig, Propagation, DoH & DNS Leak)              */
/*   - HTTP/TLS Timing Waterfall + Headers + X.509 Inspector                 */
/*   - Bufferbloat (A+..F) + Mini-iPerf TCP LAN Server/Client                */
/* ========================================================================= */

typedef struct
{
    double dnsMs;
    double tcpMs;
    double tlsMs;
    double ttfbMs;
    double downloadMs;
    double totalMs;
    DWORD httpStatus;
    DWORD contentBytes;
    int isHttps;
    int valid;
    char url[256];
    char resolvedIp[48];
    char summary[160];
} NpWaterfallMetrics;

/* DNS Pro */
void NpP2_DnsRunDig(const char *domain, const char *typeStr, const char *serverIp,
                    char *outBuf, size_t outCap);
void NpP2_DnsRunPropagation(const char *domain, const char *typeStr,
                            char *outBuf, size_t outCap);
void NpP2_DnsRunDohAndLeak(const char *domain, const char *typeStr,
                           char *outBuf, size_t outCap);

/* HTTP/TLS Waterfall */
void NpP2_HttpRunWaterfall(const char *urlInput, NpWaterfallMetrics *metrics,
                           char *reportOut, size_t reportCap);

/* Bufferbloat & Mini-iPerf */
typedef void (*NpLogCallback)(const char *line, void *userCtx);

void NpP2_RunBufferbloat(const char *pingTarget, volatile LONG *cancelFlag,
                         NpLogCallback cb, void *ctx,
                         char *gradeOut, size_t gradeCap,
                         char *summaryOut, size_t summaryCap);

void NpP2_RunIperfServer(int port, volatile LONG *cancelFlag,
                         NpLogCallback cb, void *ctx);

void NpP2_RunIperfClient(const char *host, int port, int durationSec,
                         volatile LONG *cancelFlag,
                         NpLogCallback cb, void *ctx);

#endif /* WINMON_23_NETPRO_PHASE2_H */
