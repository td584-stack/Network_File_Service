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
#include <dirent.h>
#include "nfsd.h"

//socket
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

int client_accept(int server_fd){
    int client_fd = accept(server_fd, NULL, NULL);

    if (client_fd == -1) {
        perror("accept");
        exit(EXIT_FAILURE);
    }

    printf("A client connected!\n");

    return client_fd;
}

//client messages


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

    int server_fd = create_server_socket(argv[1]);

    while (true){//for multiple clients
        int client_fd = client_accept(server_fd);
    }
    

    return 0;
}