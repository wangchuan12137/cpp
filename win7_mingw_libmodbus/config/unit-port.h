/* Upstream test sources stay byte-for-byte unchanged.
 * Only the original server's close(listening_socket) needs this on Windows. */
#ifdef _WIN32
#include <unistd.h>
#include <winsock2.h>
#define close(fd) closesocket((SOCKET) (fd))
#endif
