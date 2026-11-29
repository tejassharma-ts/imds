
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <netinet/in.h>
#include <pthread.h>
#include <sys/socket.h>
#include <unistd.h>

#define PORT 1234
#define WORKERS 5
#define LISTEN_BACKLOG 50
#define MAX_MESSAGE 1024
#define HEADER_SIZE 4

void die(const char *func) {
    perror(func);
    exit(EXIT_FAILURE);
}

void die_pthread(const char *func, int err) {
    fprintf(stderr, "%s: %s\n", func, strerror(err));
    exit(EXIT_FAILURE);
}

int write_full(int connfd, const char *buf, size_t size) {
    while (size > 0) {
        ssize_t rv = send(connfd, buf, size, MSG_NOSIGNAL);

        if (rv < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }

        if (rv == 0) {
            return -1;
        }

        buf += rv;
        size -= static_cast<size_t>(rv);
    }

    return 0;
}

int read_full(int connfd, char *buf, size_t size) {
    while (size > 0) {
        ssize_t rv = read(connfd, buf, size);

        if (rv < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }

        if (rv == 0) {
            // Connection closed before all expected bytes arrived.
            return -1;
        }

        buf += rv;
        size -= static_cast<size_t>(rv);
    }

    return 0;
}

int handle_request(int connfd) {
    char buf[MAX_MESSAGE + 1];

    uint32_t net_len;

    // Read the 4-byte message header.
    if (read_full(connfd, reinterpret_cast<char *>(&net_len), HEADER_SIZE) <
        0) {
        return -1;
    }

    // Convert network byte order to host byte order.
    uint32_t len = ntohl(net_len);

    if (len > MAX_MESSAGE) {
        fprintf(stderr, "Message too large: %u bytes\n", len);
        return -1;
    }

    // Read the message body.
    if (read_full(connfd, buf, len) < 0) {
        fprintf(stderr, "Failed to read message body\n");
        return -1;
    }

    // Null-terminate for convenient string printing.
    buf[len] = '\0';

    printf("Client says: %.*s\n", static_cast<int>(len), buf);

    // Prepare response.
    const char reply[] = "ack";
    uint32_t reply_len = static_cast<uint32_t>(strlen(reply));

    char wbuf[HEADER_SIZE + sizeof(reply)];

    uint32_t net_reply_len = htonl(reply_len);

    memcpy(wbuf, &net_reply_len, HEADER_SIZE);
    memcpy(wbuf + HEADER_SIZE, reply, reply_len);

    return write_full(connfd, wbuf, HEADER_SIZE + reply_len);
}

void process_client(int connfd) {
    printf("Client connected (fd=%d)\n", connfd);

    while (true) {
        if (handle_request(connfd) < 0) {
            break;
        }
    }

    printf("Closing client (fd=%d)\n", connfd);
    close(connfd);
}

struct Task {
    int connfd;
    Task *next;
};

struct TaskQueue {
    Task *head;
    Task *trail;

    pthread_mutex_t lock;
    pthread_cond_t cond;
};

void task_queue_init(TaskQueue *q) {
    q->head = nullptr;
    q->trail = nullptr;

    int err = pthread_mutex_init(&q->lock, nullptr);
    if (err != 0) {
        die_pthread("pthread_mutex_init", err);
    }

    err = pthread_cond_init(&q->cond, nullptr);
    if (err != 0) {
        die_pthread("pthread_cond_init", err);
    }
}

bool enqueue_task(TaskQueue *q, int connfd) {
    Task *task = static_cast<Task *>(malloc(sizeof(Task)));

    if (task == nullptr) {
        return false;
    }

    task->connfd = connfd;
    task->next = nullptr;

    pthread_mutex_lock(&q->lock);

    if (q->head == nullptr) {
        q->head = q->trail = task;
    } else {
        q->trail->next = task;
        q->trail = task;
    }

    // Notify one waiting worker.
    pthread_cond_signal(&q->cond);

    pthread_mutex_unlock(&q->lock);

    return true;
}

Task *dequeue_task(TaskQueue *q) {
    if (q->head == nullptr) {
        return nullptr;
    }

    Task *task = q->head;

    q->head = task->next;

    // Queue became empty.
    if (q->head == nullptr) {
        q->trail = nullptr;
    }

    task->next = nullptr;

    return task;
}

void *process_connection(void *arg) {
    TaskQueue *q = static_cast<TaskQueue *>(arg);

    while (true) {
        pthread_mutex_lock(&q->lock);

        // Wait until there is work.
        while (q->head == nullptr) {
            pthread_cond_wait(&q->cond, &q->lock);
        }

        // Take ownership of one task.
        Task *task = dequeue_task(q);

        // Release the queue lock BEFORE processing.
        pthread_mutex_unlock(&q->lock);

        // Process the client without holding queue mutex.
        process_client(task->connfd);

        // Task is no longer needed.
        free(task);

        // Loop back and look for more work.
    }

    return nullptr;
}

int main() {
    int fd = socket(AF_INET, SOCK_STREAM, 0);

    if (fd < 0) {
        die("socket");
    }

    struct sockaddr_in address{};

    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    address.sin_port = htons(PORT);

    int val = 1;

    if (setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &val, sizeof(val)) < 0) {
        die("setsockopt");
    }

    if (bind(fd, reinterpret_cast<struct sockaddr *>(&address),
             sizeof(address)) < 0) {
        die("bind");
    }

    if (listen(fd, LISTEN_BACKLOG) < 0) {
        die("listen");
    }

    // Initialize shared queue.
    TaskQueue queue;
    task_queue_init(&queue);

    // Create workers once.
    pthread_t threads[WORKERS];

    for (int i = 0; i < WORKERS; ++i) {
        int err =
            pthread_create(&threads[i], nullptr, process_connection, &queue);

        if (err != 0) {
            die_pthread("pthread_create", err);
        }

        pthread_detach(threads[i]);
    }

    printf("Server listening on port %d\n", PORT);

    // Main thread accepts connections and queues them.
    while (true) {
        struct sockaddr_in client_addr{};
        socklen_t peer_addr_size = sizeof(client_addr);

        int connfd =
            accept(fd, reinterpret_cast<struct sockaddr *>(&client_addr),
                   &peer_addr_size);

        if (connfd < 0) {
            if (errno == EINTR) {
                continue;
            }

            die("accept");
        }

        // Transfer connection ownership to the queue.
        if (!enqueue_task(&queue, connfd)) {
            fprintf(stderr, "Failed to allocate task\n");
            close(connfd);
        }
    }

    close(fd);
    return 0;
}
