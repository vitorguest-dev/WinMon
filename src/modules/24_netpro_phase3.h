#ifndef WINMON_24_NETPRO_PHASE3_H
#define WINMON_24_NETPRO_PHASE3_H

#include <stdint.h>

/* ========================================================================= */
/* 24_netpro_phase3.h — Phase 3 Engines for WinMon NetPro Suite              */
/*   - ARP Guard & LAN Integrity Monitor (Spoof / Gateway MAC Change)        */
/*   - WHOIS / RDAP + ASN/BGP + TCP Banner Grabber + Listening Ports Audit   */
/*   - IPv4 VLSM Planner & IPv6 Subnetter (128-bit)                          */
/* ========================================================================= */

typedef void (*NpP3LogCb)(const char *line, int isAlert, void *userCtx);

/* Tool 7: ARP Guard */
void NpP3_ArpSnapshot(char *outBuf, size_t outCap, char *statusOut, size_t statusCap);
void NpP3_ArpGuardLoop(volatile LONG *cancelFlag, NpP3LogCb cb, void *ctx);

/* Tool 8: Recon & Audit */
void NpP3_RdapLookup(const char *query, char *outBuf, size_t outCap);
void NpP3_BannerGrab(const char *hostAndPorts, char *outBuf, size_t outCap);
void NpP3_AuditListeners(char *outBuf, size_t outCap);

/* Tool 9: VLSM & IPv6 */
void NpP3_CalcVlsm(const char *baseCidr, const char *hostsList, char *outBuf, size_t outCap);
void NpP3_CalcIpv6(const char *ipv6Cidr, const char *targetPrefixStr, char *outBuf, size_t outCap);

#endif /* WINMON_24_NETPRO_PHASE3_H */
