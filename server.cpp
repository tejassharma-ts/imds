#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <netinet/in.h>
#include <pthread.h>
#include <sys/socket.h>
#include <unistd.h>

#define PORT 1234

#define LISTEN_BACKLOG 50
#define MAX_MESSSAGE 1024
#define HEADER_SIZE 4

void die(const char *func) {
    fprintf(stderr, "%s", func);
    exit(1);
}

static void msg(const char *msg) { fprintf(stderr, "%s\n", msg); }

int write_full(int connfd, char *buf, size_t header_size) {
    while (header_size) {
        ssize_t rv = write(connfd, buf, header_size);
        if (rv <= 0) {
            return -1; // error, or unexpected EOF
        }
        header_size = header_size - (size_t)rv;
        buf += rv;
    }
    return 0;
}

int read_full(int connfd, char *buf, size_t header_size) {
    while (header_size) {
        ssize_t rv = read(connfd, buf, header_size);
        if (rv <= 0) {
            return -1; // error, or unexpected EOF
        }
        header_size = header_size - (size_t)rv;
        buf += rv;
    }
    return 0;
}

int handle_request(int connfd) {
    char buf[HEADER_SIZE + MAX_MESSSAGE];
    uint32_t len; // 4 bytes of header that's why 32 bit

    int err;
    err = read_full(connfd, buf, HEADER_SIZE);
    if (err) {
        msg(errno == 0 ? "EOF" : "read() error");
        return err;
    }

    // copy header
    memcpy(&len, buf, HEADER_SIZE);
    printf("len -> %d, buf -> %s", len, buf);
    if (len > MAX_MESSSAGE) {
        die("To much data can't fucking handle.");
        return -1;
    }

    err = read_full(connfd, &buf[HEADER_SIZE], len);
    if (err) {
        die("Can't read the body");
        return -1;
    }

    fprintf(stdout, "client says: %.*s\n", len, &buf[4]);

    // reply using the same protocol
    const char reply[] = "ack";
    char wbuf[4 + sizeof(reply)];
    len = (uint32_t)strlen(reply);
    memcpy(wbuf, &len, 4);
    memcpy(&wbuf[4], reply, len);
    return write_full(connfd, wbuf, 4 + len);
}

void *process_client(void *connfd) {
    int *fd = (int *)connfd;
    printf("Client is connected\n");
    while (true) {
        if (handle_request(*fd)) {
            break;
        }
    }

    printf("Closing this client\n");
    close(*fd);
    return NULL;
}

int main() {
    int fd = socket(AF_INET, SOCK_STREAM, 0);

    if (fd < 0) {
        die("socket()");
    }
    struct sockaddr_in address;

    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    address.sin_port = htons(PORT);

    int val = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &val, sizeof(val));

    int res;
    res = bind(fd, (struct sockaddr *)&address, sizeof(address));

    if (res < 0) {
        die("bind()");
    }

    res = listen(fd, LISTEN_BACKLOG);
    if (res == -1) {
        die("listen()");
    }

    while (true) {
        struct sockaddr_in client_addr;
        socklen_t peer_addr_size = sizeof(client_addr);
        int connfd =
            accept(fd, (struct sockaddr *)&client_addr, &peer_addr_size);

        if (connfd < 0) {
            die("accept()");
        }

        int *cd = (int *)malloc(sizeof(int));
        *cd  = connfd;
        pthread_t new_thread;
        pthread_create(&new_thread, NULL, process_client, cd);
        pthread_detach(new_thread);
    }
    return 0;
}
