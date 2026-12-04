#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <errno.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <netdb.h>
#include <pthread.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <dirent.h>
#include <poll.h>
#include "nfsd.h"

static OpenFile *file_list = NULL;
//socket
//
//server
int create_server_socket(char *port) {
    struct addrinfo hints = {0};

    hints.ai_flags = AI_PASSIVE;
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;

    struct addrinfo *list;

    int result = getaddrinfo(NULL, port, &hints, &list);
    if(result != 0){
        fprintf(stderr, "getaddrinfo: %s\n", gai_strerror(result));
        exit(EXIT_FAILURE);
    }
    
    int server_fd = -1;
    for (struct addrinfo *info = list; info != NULL; info = info->ai_next) {
        server_fd = socket(info->ai_family, info->ai_socktype, info->ai_protocol);

        if (server_fd == -1) continue;

        if (bind(server_fd, info->ai_addr, info->ai_addrlen) == 0) break;

        close(server_fd);
        server_fd = -1;
    }

    if(server_fd == -1){
        fprintf(stderr, "unable to create and bind the socket\n");
        freeaddrinfo(list);
        exit(EXIT_FAILURE);
    }

    if (listen(server_fd, 5) == -1) {
        perror("listen");
        close(server_fd);
        freeaddrinfo(list);
        exit(EXIT_FAILURE);
    }
    printf("Server listening...\n");
    freeaddrinfo(list);

    return server_fd;
}

//client
int client_accept(int server_fd){
    int client_fd = accept(server_fd, NULL, NULL);

    if (client_fd == -1) {
        perror("accept");
        exit(EXIT_FAILURE);
    }

    printf("A client connected!\n");

    return client_fd;
}

//handle messages
//
//messages send by server
//
//sending messages
int send_all(int client_fd, const char *data, size_t length){
    size_t total_sent = 0;

    while (total_sent < length) {
        ssize_t bytes_sent = send(client_fd, data + total_sent, length - total_sent, 0);

        if (bytes_sent == -1) {
            if (errno == EINTR) {
                continue;
            }
            perror("send");
            return -1;
        }

        if (bytes_sent == 0){
            return -1;
        }

        total_sent += bytes_sent;
    }
    return 0;
}

//OK
void send_ok(int client_fd){
    send_all(client_fd, "OK|", 3);
}

//ER
void send_error(int client_fd, int error_code){
    char response[16];
    int length = snprintf(response, sizeof(response), "ER|%02d|", error_code);

    if(length == -1){  
        perror("snprintf");
        return;
    }

    send_all(client_fd, response, length);
}

//TX
void send_text(int client_fd, const char *message, size_t length){
    char header[32];
    int header_length = snprintf(header, sizeof(header), "TX|%zu|", length);

    if(header_length == -1){ 
        perror("snprintf");
        return;
    }

    if(send_all(client_fd, header, header_length) == -1) return;
    if(send_all(client_fd, message, length) == -1) return;
    send_all(client_fd, "|", 1);
}

//messages from client
int list_message();
int open_message(char mode, int fd, int client_fd, char *name){
    if(mode != 'R' && mode != 'W'){
        fprintf(stderr,"Invalid mode for Open.\n");
        send_error(client_fd, 1);
        return -1;
    }

    OpenFile *ptr = file_list;
    while(ptr != NULL){
        if ((ptr -> client_file == fd ) && (ptr -> client_fd == client_fd)){
            fprintf(stderr, "duplicate fd.\n");
            send_error(client_fd, 1);
            return -1;
        }

        if (strcmp(ptr->filename, name) == 0) {

            if (ptr->mode == 'W') {
                send_error(client_fd, 14);
                return -1;
            }
            
            if (ptr->mode == 'R' && mode == 'W') {
                send_error(client_fd, 13);
                return -1;
            }
        }
        ptr = ptr-> next;
    }

    int flag;
    if(mode == 'R'){
        flag = O_RDONLY;
    }
    
    if(mode == 'W'){
        flag = O_WRONLY|O_CREAT|O_TRUNC;
    }

    int fd_for_new_file = open(name, flag, 0666);

    if (fd_for_new_file == -1) {
        if (errno == ENOENT) {
            send_error(client_fd, 11);
        }
        else {
            send_error(client_fd, 10);
        }
        perror("open");
        return -1;
    }

    OpenFile *new_file = malloc(sizeof(OpenFile));

    if (new_file == NULL) {
        perror("malloc");
        close(fd_for_new_file);
        return -1;
    }   

    new_file->client_fd = client_fd;
    new_file-> client_file = fd;
    new_file->fd = fd_for_new_file;
    new_file->mode = mode;
    new_file->filename = strdup(name);
    new_file -> next = NULL;

    if (new_file -> filename == NULL){
        perror("strdup");
        close(fd_for_new_file);
        free(new_file);
        return -1;
    }

    new_file->next = file_list;
    file_list = new_file;
    send_ok(client_fd);
    return 0;
}
int close_message(int fd);
int read_message(int fd, int length);
int write_message(int fd, int length, char *buf);

//receive message
void receive_message(int client_fd) {
    char buff[4096];
    size_t used = 0;

    while (true) {
        ssize_t bytes = recv(client_fd, buff + used,
                             sizeof(buff) - used, 0);

        if (bytes == -1) {
            if (errno == EINTR) {
                continue;
            }
            perror("recv");
            break;
        }

        if (bytes == 0) {
            printf("Client disconnected.\n");
            break;
        }

        used += bytes;

        // Process complete messages
        while (used >= 3) {
            char message_type[3];
            memcpy(message_type, buff, 2);
            message_type[2] = '\0';

            // Determine how many delimiters this message needs
            int expected = -1;

            if (strcmp(message_type, "LI") == 0) {
                expected = 1;
            }
            else if (strcmp(message_type, "OP") == 0) {
                expected = 4;
            }
            else if (strcmp(message_type, "CL") == 0) {
                expected = 2;
            }
            else if (strcmp(message_type, "RE") == 0) {
                expected = 3;
            }
            else if (strcmp(message_type, "WR") == 0) {
                expected = 4;
            }
            else {
                fprintf(stderr, "Unrecognized message type.\n");
                used = 0;
                break;
            }

            // Find the end of the complete message
            int count = 0;
            size_t message_len = 0;

            for (size_t i = 0; i < used; i++) {
                if (buff[i] == '|') {
                    count++;

                    if (count == expected) {
                        message_len = i + 1;
                        break;
                    }
                }
            }

            // Message is incomplete; wait for more data
            if (message_len == 0) {
                break;
            }

            // Make a null-terminated copy without final delimiter
            char message[4096];
            memcpy(message, buff, message_len - 1);
            message[message_len - 1] = '\0';

            // Handle messages
            if (strcmp(message_type, "LI") == 0) {
                // TODO: Handle list request
            }

            else if (strcmp(message_type, "OP") == 0) {
                char *type = strtok(message, "|");
                char *mode = strtok(NULL, "|");
                char *fd_string = strtok(NULL, "|");
                char *filename = strtok(NULL, "|");

                if (type == NULL || mode == NULL ||
                    fd_string == NULL || filename == NULL ||
                    strlen(mode) != 1) {
                    send_error(client_fd, 1);
                }
                else {
                    char *endptr;
                    errno = 0;
                    long fd = strtol(fd_string, &endptr, 10);

                    if (errno != 0 || *endptr != '\0' ||
                        fd < 0 || fd > 2147483647) {
                        send_error(client_fd, 1);
                    }
                    else {
                        open_message(mode[0], (int)fd,
                                     client_fd, filename);
                    }
                }
            }

            else if (strcmp(message_type, "CL") == 0) {
                // TODO: Handle close request
            }

            else if (strcmp(message_type, "RE") == 0) {
                // TODO: Handle read request
            }

            else if (strcmp(message_type, "WR") == 0) {
                // TODO: Handle write request
            }

            // Remove the processed message from the buffer
            memmove(buff, buff + message_len, used - message_len);
            used -= message_len;
        }

        if (used == sizeof(buff)) {
            fprintf(stderr, "Receive buffer is full.\n");
            break;
        }
    }
}

//main
int main(int argc, char *argv[]){
    if (argc != 3){
        fprintf(stderr, "Usage: %s <port> <directory>\n", argv[0]);
        exit(EXIT_FAILURE);
    }

    char *portptr;
    errno = 0;
    long port = strtol(argv[1], &portptr, 10);

    if(errno ==ERANGE || portptr == argv[1] || *portptr != '\0' || port < 1 || port > 65535){
        fprintf(stderr, "Invalid port number.\n");
        exit(EXIT_FAILURE);
    }

    struct stat dir_info;
    if (stat(argv[2], &dir_info) == -1 || !S_ISDIR(dir_info.st_mode)) {
        fprintf(stderr, "Invalid directory.\n");
        exit(EXIT_FAILURE);
    }
    if (chdir(argv[2]) == -1) {
        perror("chdir");
        exit(EXIT_FAILURE);
    }

    int server_fd = create_server_socket(argv[1]);

    while (true){//for multiple clients
        int client_fd = client_accept(server_fd);
        receive_message(client_fd);


        close(client_fd);
    }
    

    return 0;
}