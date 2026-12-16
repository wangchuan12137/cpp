/* Fixed configuration for the bundled libmodbus 3.1.12; no autotools needed. */
#ifndef DEMO_LIBMODBUS_CONFIG_H
#define DEMO_LIBMODBUS_CONFIG_H
#define HAVE_INTTYPES_H 1
#define HAVE_STDINT_H 1
#define HAVE_ERRNO_H 1
#define HAVE_FCNTL_H 1
#define HAVE_LIMITS_H 1
#define HAVE_SYS_TYPES_H 1
#define HAVE_TIME_H 1
#define HAVE_UNISTD_H 1
#define HAVE_GETADDRINFO 1
#define HAVE_SELECT 1
#define HAVE_SOCKET 1
#define HAVE_DECL___CYGWIN__ 0
#define PACKAGE "libmodbus"
#define PACKAGE_VERSION "3.1.12"
#define VERSION "3.1.12"
#ifdef _WIN32
#define HAVE_WINSOCK2_H 1
#define HAVE_DECL_TIOCSRS485 0
#define HAVE_DECL_TIOCM_RTS 0
#else
#define HAVE_ARPA_INET_H 1
#define HAVE_NETINET_IN_H 1
#define HAVE_NETINET_IP_H 1
#define HAVE_NETINET_TCP_H 1
#define HAVE_SYS_SOCKET_H 1
#define HAVE_SYS_IOCTL_H 1
#define HAVE_TERMIOS_H 1
#define HAVE_LINUX_SERIAL_H 1
#define HAVE_DECL_TIOCSRS485 1
#define HAVE_DECL_TIOCM_RTS 1
#endif
#endif
