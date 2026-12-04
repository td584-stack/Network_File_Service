#ifndef _NFSD_H
#define _NFSD_H

typedef struct OpenFile {
  int client_fd;
  int client_file;
  int fd;
  char mode;
  char *filename;
  struct OpenFile *next;
} OpenFile;

int create_server_socket(char *port);
int client_accept(int server_fd);
int send_all(int client_fd, const char *data, size_t length);
void receive_message(int client_fd);
int list_message();
int open_message(char mode, int fd, int client_fd, char *name);
int close_message(int fd);
int read_message(int fd, int length);
int write_message(int fd, int length, char *buf);
void send_ok(int client_fd);
void send_error(int client_fd, int error_code);
void send_text(int client_fd, const char *message, size_t length);
send_all(int client_fd, const char *data, size_t length);

#endif
