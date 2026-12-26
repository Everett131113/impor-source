/* winsock2.h —— 给 tcc 用的最小声明垫片（不是完整 WinSock 头）
 *
 * 背景：随包 tcc 自带 winapi/windows.h，但没有 Windows SDK 的 winsock2.h，
 * 于是 impor_bind_socket.c 用 tcc 编不过；本机 Dev-Cpp 的 gcc 又缺 cc1.exe。
 * 这份垫片只声明这个绑定真正用到的类型、常量、函数，够 tcc 编出同功能 DLL。
 *
 * 用法（只影响 tcc 构建，gcc 构建仍用真正的 winsock2.h）：
 *   tcc -I<tccshim> -I<tcc>\include -shared -o impor_bind_socket.dll \
 *       impor_bind_socket.c ws2_32.def
 */
#ifndef IMPOR_WINSOCK2_SHIM_H
#define IMPOR_WINSOCK2_SHIM_H

#include <windows.h>

typedef UINT_PTR SOCKET;
#define INVALID_SOCKET (SOCKET)(~0)
#define SOCKET_ERROR (-1)

struct in_addr { unsigned long s_addr; };
struct sockaddr { unsigned short sa_family; char sa_data[14]; };
struct sockaddr_in {
    short sin_family;
    unsigned short sin_port;
    struct in_addr sin_addr;
    char sin_zero[8];
};
struct timeval { long tv_sec; long tv_usec; };

#ifndef FD_SETSIZE
#define FD_SETSIZE 64
#endif
typedef struct fd_set {
    unsigned int fd_count;
    SOCKET fd_array[FD_SETSIZE];
} fd_set;

#define FD_ZERO(s) ((s)->fd_count = 0)
#define FD_SET(fd, s) do { if ((s)->fd_count < FD_SETSIZE) (s)->fd_array[(s)->fd_count++] = (fd); } while (0)

typedef struct { char pad[512]; } WSADATA;

#ifndef MAKEWORD
#define MAKEWORD(a, b) ((WORD)(((BYTE)(a)) | ((WORD)((BYTE)(b))) << 8))
#endif

#define AF_INET 2
#define SOCK_STREAM 1
#define IPPROTO_TCP 6
#define SOL_SOCKET 0xffff
#define SO_REUSEADDR 0x0004
#define TCP_NODELAY 0x0001
#define SOMAXCONN 0x7fffffff
#define INADDR_ANY ((unsigned long)0x00000000)
#define INADDR_NONE ((unsigned long)0xffffffff)
#ifndef WSAEWOULDBLOCK
#define WSAEWOULDBLOCK 10035
#endif
#ifndef FIONBIO
#define FIONBIO 0x8004667eL
#endif

int WSAStartup(WORD wVersionRequested, WSADATA *lpWSAData);
int WSAGetLastError(void);
SOCKET socket(int af, int type, int protocol);
int bind(SOCKET s, const struct sockaddr *name, int namelen);
int listen(SOCKET s, int backlog);
SOCKET accept(SOCKET s, struct sockaddr *addr, int *addrlen);
int select(int nfds, fd_set *readfds, fd_set *writefds, fd_set *exceptfds, const struct timeval *timeout);
int recv(SOCKET s, char *buf, int len, int flags);
int send(SOCKET s, const char *buf, int len, int flags);
int closesocket(SOCKET s);
int setsockopt(SOCKET s, int level, int optname, const char *optval, int optlen);
int getsockname(SOCKET s, struct sockaddr *name, int *namelen);
int getpeername(SOCKET s, struct sockaddr *name, int *namelen);
int ioctlsocket(SOCKET s, long cmd, unsigned long *argp);
unsigned long inet_addr(const char *cp);
const char *inet_ntop(int af, const void *src, char *dst, size_t size);
unsigned short htons(unsigned short hostshort);
unsigned short ntohs(unsigned short netshort);
unsigned long htonl(unsigned long hostlong);
unsigned long ntohl(unsigned long netlong);

#endif /* IMPOR_WINSOCK2_SHIM_H */
