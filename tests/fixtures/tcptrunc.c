/* recv(MSG_TRUNC) on a TCP socket counts or discards the bytes without
 * writing the buffer, with and without MSG_PEEK; on UDP it copies what fits
 * and reports the datagram's length. Self-checking; the expected output is a
 * real kernel's. */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static void dump(const char *what, long n, const unsigned char *b) {
    if (n < 0) { printf("%s=-1 errno=%d\n", what, errno); return; }
    printf("%s=%ld buf=%02x%02x%02x%02x\n", what, n, b[0], b[1], b[2], b[3]);
}

int main(void) {
    struct sockaddr_in sa = { .sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
    socklen_t sl = sizeof sa;
    int l = socket(AF_INET, SOCK_STREAM, 0);
    bind(l, (struct sockaddr *)&sa, sizeof sa);
    listen(l, 1);
    getsockname(l, (struct sockaddr *)&sa, &sl);
    int s = socket(AF_INET, SOCK_STREAM, 0);
    connect(s, (struct sockaddr *)&sa, sizeof sa);
    int r = accept(l, NULL, NULL);
    send(s, "abcdefgh", 8, 0);
    usleep(100000);
    unsigned char b[4];
    memset(b, 0xa5, 4);
    dump("tcp_peek_trunc", recv(r, b, 4, MSG_TRUNC | MSG_PEEK), b);
    struct sockaddr_storage from;
    socklen_t fl = sizeof from;
    long fn = recvfrom(r, b, 4, MSG_TRUNC | MSG_PEEK, (struct sockaddr *)&from, &fl);
    printf("tcp_trunc_from=%ld addrlen=%u\n", fn, (unsigned)fl);
    memset(b, 0xa5, 4);
    dump("tcp_trunc", recv(r, b, 4, MSG_TRUNC), b);
    memset(b, 0xa5, 4);
    dump("tcp_read", recv(r, b, 4, 0), b);
    close(s); close(r); close(l);

    int u = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in ua = { .sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
    socklen_t ul = sizeof ua;
    bind(u, (struct sockaddr *)&ua, sizeof ua);
    getsockname(u, (struct sockaddr *)&ua, &ul);
    sendto(u, "abcdefgh", 8, 0, (struct sockaddr *)&ua, sizeof ua);
    memset(b, 0xa5, 4);
    dump("udp_trunc", recv(u, b, 4, MSG_TRUNC), b);
    close(u);
    puts("done");
    return 0;
}
