/*
 * l06_udptcp.h - Bai 06: UDP va TCP voi lwIP raw API.  Ly thuyet: docs/lesson06-udp-tcp-raw.html
 */
#ifndef L06_UDPTCP_H
#define L06_UDPTCP_H

#define L06_UDP_PORT   5000U   /* UDP echo server */
#define L06_TCP_PORT   5001U   /* TCP echo server */

void L06_Init(void);
void L06_MainFunction(void);

#endif /* L06_UDPTCP_H */
