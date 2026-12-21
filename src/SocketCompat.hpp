// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Include after the platform socket headers. Avoid a process-wide SIGPIPE
// handler: the Soapy module lives inside another application's process.
namespace rsr200 {
#ifdef MSG_NOSIGNAL
constexpr int socketSendFlags = MSG_NOSIGNAL;
#else
constexpr int socketSendFlags = 0;
#endif
template<class Socket>
inline bool configureNoSigPipe(Socket sock)
{
#ifdef SO_NOSIGPIPE
    int yes = 1;
    return ::setsockopt(sock, SOL_SOCKET, SO_NOSIGPIPE, &yes, sizeof(yes)) == 0;
#else
    (void)sock;
    return true;
#endif
}
}
