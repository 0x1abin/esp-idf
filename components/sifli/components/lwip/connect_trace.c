// SPDX-License-Identifier: Apache-2.0
// Optional diagnostic for the pinned single-core SiFli lwIP port.
#include "lwip/api.h"
#include "lwip/priv/sockets_priv.h"
#include "lwip/sockets.h"
#include "lwip/sys.h"
#include "lwip/tcp.h"
#include <stdbool.h>
#include <errno.h>
#include <stdio.h>

int __real_lwip_select(int, fd_set *, fd_set *, fd_set *, struct timeval *);

int __wrap_lwip_select(int nfds, fd_set *readfds, fd_set *writefds, fd_set *errors, struct timeval *timeout)
{
    // esp-tls uses select(fd + 1, ..., &writefds, ...) for nonblocking
    // connects. Remember the highest watched descriptor before select clears it.
    int fd = nfds - 1;
    bool watching = writefds && fd >= LWIP_SOCKET_OFFSET && fd < LWIP_SOCKET_OFFSET + NUM_SOCKETS
                    && FD_ISSET(fd, writefds);
    int rc = __real_lwip_select(nfds, readfds, writefds, errors, timeout);
    if (!watching || rc != 0)
        return rc;

    int saved = errno;
    int state = -1, retries = 0, unacked = 0, unsent = 0, rto = 0, active = 0;
    // Snapshot under the port's protection. Do not log, block, or retain
    // pointers to a PCB after releasing the critical section.
    SYS_ARCH_DECL_PROTECT(level);
    SYS_ARCH_PROTECT(level);
    for (int i = LWIP_SOCKET_OFFSET; i < LWIP_SOCKET_OFFSET + NUM_SOCKETS; ++i) {
        struct lwip_sock *sock = lwip_socket_dbg_get_socket(i);
        if (!sock || !sock->conn)
            continue;
        ++active;
        if (i != fd || NETCONNTYPE_GROUP(sock->conn->type) != NETCONN_TCP)
            continue;
        const struct tcp_pcb *pcb = sock->conn->pcb.tcp;
        if (pcb) {
            state = pcb->state;
            retries = pcb->nrtx;
            unacked = pcb->unacked != NULL;
            unsent = pcb->unsent != NULL;
            rto = pcb->rto;
        }
    }
    SYS_ARCH_UNPROTECT(level);
    if (state >= 0)
        printf("netdiag timeout fd=%d syn_sent=%d state=%d rtx=%d unacked=%d unsent=%d rto=%d active=%d\n",
               fd, state == SYN_SENT, state, retries, unacked, unsent, rto, active);
    errno = saved;
    return rc;
}
