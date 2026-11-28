#include <cstdint>
#include <cstdio>
#include <iostream>
#include <netinet/in.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define PORT 1234
#define MAX_MESSSAGE 1024
#define HEADER_SIZE 4

static void msg(const char *msg) { fprintf(stderr, "%s\n", msg); }

void die(const char *func) {
    fprintf(stderr, "%s\n", func);
    exit(1);
}

int write_full(int connfd, char *buf, size_t n) {
    while (n) {
        ssize_t rv = write(connfd, buf, n);
        if (rv < 0 || rv == EOF) {
            return -1;
        }
        n = n - (size_t)rv;
        buf += rv;
    }
    return 0;
}

int read_full(int connfd, char *buf, size_t n) {
    while (n) {
        ssize_t rv = read(connfd, buf, n);
        if (rv < 0 || rv == EOF) {
            return -1;
        }
        n = n - (size_t)rv;
        buf += rv;
    }
    return 0;
}

int32_t query(int fd, const char *message) {
    char buf[HEADER_SIZE + MAX_MESSSAGE];
    uint32_t len = (uint32_t)strlen(message);

    if (len > MAX_MESSSAGE) {
        die("To long message");
        return -1;
    }

    memcpy(buf, &len, HEADER_SIZE);
    memcpy(&buf[4], message, len);

    int err;
    err = write_full(fd, buf, len + HEADER_SIZE);
    if (err) {
        return -1;
    }

    // reading the server response

    char rbuf[HEADER_SIZE + MAX_MESSSAGE];
    err = read_full(fd, rbuf, HEADER_SIZE);
    if (err) {
        msg(errno == 0 ? "EOF" : "read() error");
        return err;
    }

    // copy header
    memcpy(&len, rbuf, HEADER_SIZE);
    if (len > MAX_MESSSAGE) {
        die("To much data can't fucking handle.");
        return -1;
    }

    err = read_full(fd, &rbuf[HEADER_SIZE], len);
    if (err) {
        die("Can't read the body");
        return -1;
    }

    // succesfully reads bytes
    printf("server says: %.*s\n", len, &rbuf[4]);
    return 0;
}

int main() {
    int fd = socket(AF_INET, SOCK_STREAM, 0);

    if (fd < 0) {
        die("socket()");
    }
    struct sockaddr_in address;

    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons(PORT);

    int rv = connect(fd, (const struct sockaddr *)&address, sizeof(address));
    if (rv) {
        die("connect");
    }

    int32_t err;
    char buf[1024];
    while (true) {
        fgets(buf, sizeof(buf), stdin);

        err = query(fd, buf);
        if (err) {
            goto LCLOSE;
        }
    }

LCLOSE:
    close(fd);
    die("query()");

    return 0;
}
