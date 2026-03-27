/*
 * static_server.c
 *
 * Compile:
 *   gcc -std=gnu11 -g -Wall -Wextra -o main main.c
 *
 * Run:
 *   ./server [port] [root_directory]
 * Example:
 *   ./server 8080 /var/www
 *
 * Notes:
 * - Simple HTTP/1.0 server. Closes connection after response.
 * - Forks a child per connection.
 * - Protects against directory traversal using realpath().
 * - Serves index.html for directory requests.
 */

#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <time.h>

#define BACKLOG 64
#define BUF_SIZE 8192
#define PATH_MAX 2049

static const char *default_index = "index.html";

/* Simple map of file extensions to MIME types */
const char *mime_type_for_path(const char *path) {
    const char *ext = strrchr(path, '.');
    if (!ext) return "application/octet-stream";
    ext++; // skip '.'
    if (strcasecmp(ext, "html") == 0 || strcasecmp(ext, "htm") == 0) return "text/html; charset=utf-8";
    if (strcasecmp(ext, "css") == 0) return "text/css; charset=utf-8";
    if (strcasecmp(ext, "js") == 0) return "application/javascript; charset=utf-8";
    if (strcasecmp(ext, "json") == 0) return "application/json";
    if (strcasecmp(ext, "png") == 0) return "image/png";
    if (strcasecmp(ext, "jpg") == 0 || strcasecmp(ext, "jpeg") == 0) return "image/jpeg";
    if (strcasecmp(ext, "gif") == 0) return "image/gif";
    if (strcasecmp(ext, "svg") == 0) return "image/svg+xml";
    if (strcasecmp(ext, "txt") == 0) return "text/plain; charset=utf-8";
    if (strcasecmp(ext, "pdf") == 0) return "application/pdf";
    if (strcasecmp(ext, "ico") == 0) return "image/x-icon";
    return "application/octet-stream";
}

/* Write all bytes to socket (handles partial writes) */
ssize_t write_all(int fd, const void *buf, size_t count) {
    const char *p = buf;
    size_t left = count;
    while (left > 0) {
        ssize_t w = write(fd, p, left);
        if (w <= 0) {
            if (w < 0 && errno == EINTR) continue;
            return -1;
        }
        left -= w;
        p += w;
    }
    return (ssize_t)count;
}

/* Send a formatted HTTP response header */
int send_response_header(int client_fd, int status_code, const char *reason,
                         const char *content_type, size_t content_length) {
    char header[1024];
    time_t now = time(NULL);
    struct tm tm = *gmtime(&now);
    char datebuf[128];
    strftime(datebuf, sizeof(datebuf), "%a, %d %b %Y %H:%M:%S GMT", &tm);

    int n = snprintf(header, sizeof(header),
        "HTTP/1.0 %d %s\r\n"
        "Date: %s\r\n"
        "Server: simple-c-static/0.1\r\n"
        "Content-Length: %zu\r\n"
        "Content-Type: %s\r\n"
        "Connection: close\r\n"
        "\r\n",
        status_code, reason, datebuf, content_length, content_type ? content_type : "application/octet-stream");

    if (n < 0 || (size_t)n >= sizeof(header)) return -1;
    return (write_all(client_fd, header, (size_t)n) == (ssize_t)n) ? 0 : -1;
}

/* Send a small text error page */
void send_error_page(int client_fd, int status_code, const char *reason, const char *message) {
    char body[1024];
    int n = snprintf(body, sizeof(body),
        "<html><head><title>%d %s</title></head>"
        "<body><h1>%d %s</h1><p>%s</p></body></html>\n",
        status_code, reason, status_code, reason, message ? message : "");
    const char *ctype = "text/html; charset=utf-8";
    send_response_header(client_fd, status_code, reason, ctype, (size_t)n);
    write_all(client_fd, body, (size_t)n);
}

/* Normalize request path and prevent directory traversal.
 * root_real: absolute path to root dir (must end without trailing slash unless root is "/")
 * url_path: path from HTTP request, e.g. "/images/pic.png"
 * out_resolved: buffer to receive resolved absolute path (size PATH_MAX)
 * Returns 0 on success, -1 on error (and writes appropriate error to client_fd if provided)
 */
int resolve_path_under_root(const char *root_real, const char *url_path, char *out_resolved, size_t out_size) {
    // Remove query string if present
    char path_buf[PATH_MAX];
    size_t len = strlen(url_path);
    size_t copy_len = len;
    const char *q = strchr(url_path, '?');
    if (q) copy_len = (size_t)(q - url_path);
    if (copy_len == 0) copy_len = 1; // at least "/"
    if (copy_len >= sizeof(path_buf)) return -1;
    memcpy(path_buf, url_path, copy_len);
    path_buf[copy_len] = '\0';

    // If path ends with '/', append index
    if (path_buf[copy_len - 1] == '/') {
        if (snprintf(path_buf + copy_len, sizeof(path_buf) - copy_len, "%s", default_index) >= (int)(sizeof(path_buf) - copy_len)) {
            return -1;
        }
    }

    // Prevent absolute filesystem path from URL (should start with '/')
    if (path_buf[0] != '/') return -1;

    // Construct candidate path: root + path_buf
    char candidate[PATH_MAX];
    int r = snprintf(candidate, sizeof(candidate), "%s%s", root_real, path_buf);
    if (r < 0 || (size_t)r >= sizeof(candidate)) return -1;

    // Resolve real path
    if (!realpath(candidate, out_resolved)) {
        return -1;
    }

    // Ensure out_resolved starts with root_real
    size_t root_len = strlen(root_real);
    if (strncmp(out_resolved, root_real, root_len) != 0) {
        return -1;
    }
    // If root_real does not end with '/', ensure next char is '/' or NUL; but since we concatenated root+path that starts with '/', it's fine.
    return 0;
}

void handle_client(int client_fd, const char *root_real) {
    char buf[BUF_SIZE];
    ssize_t r = read(client_fd, buf, sizeof(buf) - 1);
    if (r <= 0) {
        close(client_fd);
        return;
    }
    buf[r] = '\0';

    // Very simple request-line parsing: GET /path HTTP/1.0 or HTTP/1.1
    char method[16], path[PATH_MAX], protocol[32];
    if (sscanf(buf, "%15s %1023s %31s", method, path, protocol) != 3) {
        send_error_page(client_fd, 400, "Bad Request", "Cannot parse request line.");
        close(client_fd);
        return;
    }

    if (strcmp(method, "GET") != 0 && strcmp(method, "HEAD") != 0) {
        send_error_page(client_fd, 405, "Method Not Allowed", "Only GET and HEAD are supported.");
        close(client_fd);
        return;
    }

    // Resolve requested filesystem path under root
    char resolved[PATH_MAX];
    if (resolve_path_under_root(root_real, path, resolved, sizeof(resolved)) != 0) {
        send_error_page(client_fd, 403, "Forbidden", "Access denied.");
        close(client_fd);
        return;
    }

    struct stat st;
    if (stat(resolved, &st) != 0) {
        send_error_page(client_fd, 404, "Not Found", "The requested resource was not found.");
        close(client_fd);
        return;
    }

    if (S_ISDIR(st.st_mode)) {
        // If path points to directory, try to serve index.html inside it
        char index_path[PATH_MAX];
        int n = snprintf(index_path, sizeof(index_path), "%s/%s", resolved, default_index);
        if (n < 0 || n >= (int)sizeof(index_path) || stat(index_path, &st) != 0) {
            send_error_page(client_fd, 403, "Forbidden", "Directory listing is not allowed.");
            close(client_fd);
            return;
        }
        strncpy(resolved, index_path, sizeof(resolved));
    }

    if (!S_ISREG(st.st_mode)) {
        send_error_page(client_fd, 403, "Forbidden", "Not a regular file.");
        close(client_fd);
        return;
    }

    // Open and send file
    int fd = open(resolved, O_RDONLY);
    if (fd < 0) {
        send_error_page(client_fd, 500, "Internal Server Error", "Cannot open file.");
        close(client_fd);
        return;
    }

    const char *ctype = mime_type_for_path(resolved);
    size_t content_length = (size_t)st.st_size;

    if (send_response_header(client_fd, 200, "OK", ctype, content_length) != 0) {
        close(fd);
        close(client_fd);
        return;
    }

    if (strcmp(method, "HEAD") == 0) {
        // don't send body
        close(fd);
        close(client_fd);
        return;
    }

    // Send file in a loop (portable)
    ssize_t to_read;
    while ((to_read = read(fd, buf, sizeof(buf))) > 0) {
        if (write_all(client_fd, buf, (size_t)to_read) != to_read) break;
    }

    close(fd);
    close(client_fd);
}

/* Reap child processes to avoid zombies */
void handle_sigchld(int sig) {
    (void)sig;
    while (waitpid(-1, NULL, WNOHANG) > 0) {}
}

int main(int argc, char **argv) {
    int port = 8080;
    const char *root_dir = ".";

    if (argc >= 2) port = atoi(argv[1]);
    if (argc >= 3) root_dir = argv[2];

    // Resolve root_dir to an absolute path
    char root_real[PATH_MAX];
    if (!realpath(root_dir, root_real)) {
        fprintf(stderr, "Error: cannot resolve root directory '%s': %s\n", root_dir, strerror(errno));
        return 1;
    }
    // Remove trailing slash unless root is "/"
    size_t rl = strlen(root_real);
    if (rl > 1 && root_real[rl - 1] == '/') root_real[rl - 1] = '\0';

    // Setup SIGCHLD handler
    struct sigaction sa;
    sa.sa_handler = handle_sigchld;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESTART;
    if (sigaction(SIGCHLD, &sa, NULL) == -1) {
        perror("sigaction");
        return 1;
    }

    int listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (listen_fd < 0) {
        perror("socket");
        return 1;
    }

    int opt = 1;
    setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port);
    addr.sin_addr.s_addr = INADDR_ANY;

    if (bind(listen_fd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        perror("bind");
        close(listen_fd);
        return 1;
    }

    if (listen(listen_fd, BACKLOG) < 0) {
        perror("listen");
        close(listen_fd);
        return 1;
    }

    printf("Serving %s on port %d\n", root_real, port);

    while (1) {
        struct sockaddr_in cli;
        socklen_t cli_len = sizeof(cli);
        int client_fd = accept(listen_fd, (struct sockaddr*)&cli, &cli_len);
        if (client_fd < 0) {
            if (errno == EINTR) continue;
            perror("accept");
            break;
        }

        pid_t pid = fork();
        if (pid < 0) {
            perror("fork");
            close(client_fd);
            continue;
        } else if (pid == 0) {
            // child
            close(listen_fd);
            handle_client(client_fd, root_real);
            exit(0);
        } else {
            // parent
            close(client_fd);
        }
    }

    close(listen_fd);
    return 0;
}