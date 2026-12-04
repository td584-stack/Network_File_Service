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
#include <signal.h>
#include "nfsd.h"

static OpenFile *file_list = NULL;


static pthread_mutex_t file_list_lock = PTHREAD_MUTEX_INITIALIZER;


static __thread char * strtok_state;
#define strtok(str, delim) strtok_r((str),(delim),&strtok_state)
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
//
//LI
int list_message(int client_fd){
    DIR *dir = opendir(".");

    if (dir == NULL) {
        perror("opendir");
        send_error(client_fd, 10);
        return -1;
    }

    size_t capacity = 4096;
    size_t used = 0;
    char *response = malloc(capacity);

    if (response == NULL) {
        perror("malloc");
        closedir(dir);
        send_error(client_fd, 10);
        return -1;
    }

    struct dirent *entry;

    while ((entry = readdir(dir)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) {
            continue;
        }

        char status = '-';
        OpenFile *ptr = file_list;

        while (ptr != NULL) {
            if (strcmp(ptr->filename, entry->d_name) == 0) {
                status = (ptr->mode == 'R') ? 'r' : 'w';
                break;
            }
            ptr = ptr->next;
        }

        size_t needed = strlen(entry->d_name) + 3;

        if (used + needed > capacity) {
            size_t new_capacity = capacity * 2;
            while (used + needed > new_capacity) {
                new_capacity *= 2;
            }

            char *new_response = realloc(response, new_capacity);

            if (new_response == NULL) {
                perror("realloc");
                free(response);
                closedir(dir);
                send_error(client_fd, 10);
                return -1;
            }

            response = new_response;
            capacity = new_capacity;
        }

        int written = snprintf(response + used, capacity - used, "%c %s\n", status, entry->d_name);

        if (written < 0 || (size_t)written >= capacity - used) {
            free(response);
            closedir(dir);
            send_error(client_fd, 10);
            return -1;
        }

        used += (size_t)written;
    }

    closedir(dir);
    send_text(client_fd, response, (int)used);

    free(response);
    return 0;
}

//OP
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

//CL
int close_message(int client_file, int client_fd) {
    OpenFile *ptr = file_list;
    OpenFile *prev = NULL;
    while (ptr != NULL) {

        if (ptr->client_file == client_file && ptr->client_fd == client_fd) {
            if(close(ptr->fd)==-1){
                perror("close");
                return -1;
            }
            if (prev == NULL) {
                file_list = ptr->next;
            }
            else {
                prev->next = ptr->next;
            }
            free(ptr->filename);
            free(ptr);
            send_ok(client_fd);
            return 0;
        }

        prev = ptr;
        ptr = ptr->next;
    }

    send_error(client_fd, 12);
    return -1;
}

//RE
int read_message(int client_file, int client_fd, int length){
    if (length <= 0 || length > 4096) {
        send_error(client_fd, 1);
        return -1;
    }
    OpenFile *ptr = file_list;
    while (ptr != NULL) {
        if (ptr->client_file == client_file && ptr->client_fd == client_fd) {
            if (ptr->mode != 'R') {
                send_error(client_fd, 12);
	            return -1;
                send_error(client_fd, 14);
                return -1;
            }
            char *buffer = malloc(length);
            if(buffer == NULL){
                perror("malloc");
                send_error(client_fd, 10);
                return -1;
            }
            ssize_t bytes_read;
            do {
                bytes_read = read(ptr->fd, buffer, length);
            } while (bytes_read == -1 && errno == EINTR);
            if(bytes_read == -1){
                perror("read");
                free(buffer);
                send_error(client_fd, 10);
                return -1;
            }
            send_text(client_fd, buffer, bytes_read);
            free(buffer);
            return 0;
        }
        ptr = ptr->next;
    }
    send_error(client_fd, 12);
    return -1;
}

//WR
int write_message(int client_file, int client_fd, int length, char *buf){
    if (length < 0 || length > 4096) {
        send_error(client_fd, 1);
        return -1;
    }

    OpenFile *ptr = file_list;

    while(ptr!= NULL && !(ptr->client_file == client_file && ptr->client_fd == client_fd) ){
        ptr = ptr -> next;
    }

    if(ptr == NULL){
        send_error(client_fd, 12);
        return -1;
    }

    if(ptr ->mode != 'W'){
        send_error(client_fd, 12);
        return -1;
        send_error(client_fd, 13);
        return -1;
    }

    size_t total_written = 0;

    while (total_written < (size_t)length) {
        ssize_t bytes_written;
        do{
            bytes_written = write( ptr->fd, buf + total_written, (size_t)length - total_written);
        } while (bytes_written == -1 && errno == EINTR);

        if(bytes_written <= 0){
            perror("write");
            send_error(client_fd, 10);
            return -1;
        }

        total_written += bytes_written;
    }
    send_ok(client_fd);
    return 0;
    
}

#define MAX_LARGE_WRITE (64L * 1024 * 1024)

static int large_write(int client_fd, char *buff, size_t used,
                       char *first, char *second, char *third, long payload_length) {
    char fd_string[32];
    size_t fd_len = second - (first + 1);
    if (fd_len == 0 || fd_len >= sizeof(fd_string)) {
        send_error(client_fd, 1);
        return -1;
    }
    memcpy(fd_string, first + 1, fd_len);
    fd_string[fd_len] = '\0';

    char *endptr;
    errno = 0;
    long client_file = strtol(fd_string, &endptr, 10);
    if (errno != 0 || *endptr != '\0' || client_file < 0 || client_file > 2147483647) {
        send_error(client_fd, 1);
        return -1;
    }
    if (payload_length > MAX_LARGE_WRITE) {
        send_error(client_fd, 1);
        return -1;
    }

    char *payload = malloc((size_t)payload_length);
    if (payload == NULL) {
        perror("malloc");
        send_error(client_fd, 10);
        return -1;
    }

    // payload bytes already sitting in buff after the header
    size_t header_length = (third + 1) - buff;
    size_t have = used - header_length;
    memcpy(payload, third + 1, have);

    // the rest comes straight off the socket
    while (have < (size_t)payload_length) {
        ssize_t r = recv(client_fd, payload + have, (size_t)payload_length - have, 0);
        if (r == -1 && errno == EINTR) continue;
        if (r <= 0) {
            free(payload);
            return -1;
        }
        have += (size_t)r;
    }

    char last;
    ssize_t r;
    do {
        r = recv(client_fd, &last, 1, 0);
    } while (r == -1 && errno == EINTR);
    if (r <= 0) {
        free(payload);
        return -1;
    }
    if (last != '|') {
        send_error(client_fd, 1);
        free(payload);
        return -1;
    }

    pthread_mutex_lock(&file_list_lock);
    OpenFile *ptr = file_list;
    while (ptr != NULL && !(ptr->client_file == client_file && ptr->client_fd == client_fd)) {
        ptr = ptr->next;
    }
    if (ptr == NULL || ptr->mode != 'W') {
        send_error(client_fd, 12);
    }
    else {
        size_t total_written = 0;
        bool failed = false;
        while (total_written < (size_t)payload_length) {
            ssize_t w = write(ptr->fd, payload + total_written, (size_t)payload_length - total_written);
            if (w == -1 && errno == EINTR) continue;
            if (w <= 0) {
                perror("write");
                failed = true;
                break;
            }
            total_written += (size_t)w;
        }
        if (failed) {
            send_error(client_fd, 10);
        }
        else {
            send_ok(client_fd);
        }
    }
    pthread_mutex_unlock(&file_list_lock);

    free(payload);
    return 0;
}


//receive message
void receive_message(int client_fd) {
    char buff[4096];
    size_t used = 0;

    while (true) {
        ssize_t bytes = recv(client_fd, buff + used, sizeof(buff) - used, 0);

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
        // handle messages
        //LI, OP, CL, RE, WR, OK, TX, ER
        //OK, TX, ER are sent by server
        while (used > 0 && (buff[0] == '\n' || buff[0] == '\r')) {
            memmove(buff, buff + 1, used - 1);
            used--;
        }
        while (used >= 3) {
           if (buff[2] != '|') {
		send_error(client_fd, 1);
		return;
	  	}
		
	    char message_type[3];
            memcpy(message_type, buff, 2);
            message_type[2] = '\0';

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
                send_error(client_fd, 1);
		used = 0;
                break;
            }
            size_t message_len = 0;

            if (strcmp(message_type, "WR") == 0) {
                char *first = memchr(buff, '|', used);
                char *second = first ? memchr(first + 1, '|', used - (first + 1 - buff)) : NULL;
                char *third = second ? memchr(second + 1, '|', used - (second + 1 - buff)) : NULL;

                if (third == NULL) {
                    break; 
                }
                char length_string[32];
                size_t length_size = third - (second + 1);

                if (length_size == 0 || length_size >= sizeof(length_string)) {
                    send_error(client_fd, 1);
                    return;
                }

                memcpy(length_string, second + 1, length_size);
                length_string[length_size] = '\0';

                char *endptr;
                errno = 0;
                long payload_length = strtol(length_string, &endptr, 10);

		if (errno == 0 && *endptr == '\0' && payload_length >= 0 &&
                    (size_t)((third + 1) - buff) + (size_t)payload_length + 1 > sizeof(buff)) {
                    if (large_write(client_fd, buff, used, first, second, third, payload_length) == -1) {
                        return;
                    }
                    used = 0;
                    continue;
                }
	

                if (errno != 0 || *endptr != '\0' || payload_length < 0 || payload_length > 4096) {
                    send_error(client_fd, 1);
               	    return;
		        }

                // Calculate total message size:
                // header + payload + final '|'.
                size_t header_length = (third + 1) - buff;
                size_t total_length = header_length + (size_t)payload_length + 1;

                if (total_length > sizeof(buff)) {
                    send_error(client_fd, 1);
                    return;
                }

                if (used < total_length) {
                    break; // Wait for the rest of the payload.
                }

                if (buff[total_length - 1] != '|') {
                   send_error(client_fd, 1);
                    return;

                    char *newline = memchr(buff, '\n', used);
                    if (newline == NULL) {
                        break;
                    }

                    send_error(client_fd, 1);
                    size_t discard = newline - buff + 1;
                    memmove(buff, buff + discard, used - discard);
                    used -= discard;

                    continue;
                }

                message_len = total_length;
                
            }
            else {
                int count = 0;

                for (size_t i = 0; i < used; i++) {
                    if (buff[i] == '|') {
                        count++;

                        if (count == expected) {
                            message_len = i + 1;
                            break;
                        }
                    }
                }

                if (message_len == 0) {
                    char *newline = memchr(buff, '\n', used);

                        if (newline != NULL) {
                            send_error(client_fd, 1);

                            size_t discard = newline - buff + 1;
                            memmove(buff, buff + discard, used - discard);
                            used -= discard;

                            continue;
                        }
                    break;
                }
            }

            char message[4096];
            memcpy(message, buff, message_len - 1);
            message[message_len - 1] = '\0';

            // Handle messages
            if (strcmp(message_type, "LI") == 0) {
                char *type = strtok(message, "|");
                char *extra = strtok(NULL, "|");
                if(type == NULL || extra != NULL) {
                    send_error(client_fd, 1);
                }
                else {
                	pthread_mutex_lock(&file_list_lock);    
			        list_message(client_fd);
			        pthread_mutex_unlock(&file_list_lock);
                }
            }

            else if (strcmp(message_type, "OP") == 0) {
                char *type = strtok(message, "|");
                char *mode = strtok(NULL, "|");
                char *fd_string = strtok(NULL, "|");
                char *filename = strtok(NULL, "|");
                char *extra = strtok(NULL, "|");

                if (type == NULL || mode == NULL ||fd_string == NULL || filename == NULL || strlen(mode) != 1 || extra != NULL) {
                    send_error(client_fd, 1);
                }
                else {
                    char *endptr;
                    errno = 0;
                    long fd = strtol(fd_string, &endptr, 10);

                    if (errno != 0 || *endptr != '\0' || fd < 0 || fd > 2147483647) {
                        send_error(client_fd, 1);
                    }
                    else {
			            pthread_mutex_lock(&file_list_lock);
                        open_message(mode[0], (int)fd, client_fd, filename);
                    	pthread_mutex_unlock(&file_list_lock);
		            }
                }
            }

            else if (strcmp(message_type, "CL") == 0) {
                char *type = strtok(message, "|");
                char *fd_string = strtok(NULL, "|");
                char *extra = strtok(NULL, "|");
                if (type == NULL ||fd_string == NULL||extra != NULL) {
                    send_error(client_fd, 1);
                }
                else{
                    char *endptr;
                    errno = 0;
                    long fd = strtol(fd_string, &endptr, 10);

                    if (errno != 0 || *endptr != '\0' || fd < 0 || fd > 2147483647) {
                        send_error(client_fd, 1);
                    }
                    else {
		            	pthread_mutex_lock(&file_list_lock);   
                        close_message((int)fd, client_fd);
		            	pthread_mutex_unlock(&file_list_lock);
                    }
                }
            }

            else if (strcmp(message_type, "RE") == 0) {
                char *type = strtok(message, "|");
                char *fd_string = strtok(NULL, "|");
                char *length_string = strtok(NULL, "|");
                char *extra = strtok(NULL, "|");
                if (type == NULL ||fd_string == NULL||length_string == NULL||extra != NULL) {
                    send_error(client_fd, 1);
                }
                else{
                    char *endptr;
                    errno = 0;
                    long fd = strtol(fd_string, &endptr, 10);

                    if (errno != 0 || *endptr != '\0' || fd < 0 || fd > 2147483647) {
                        send_error(client_fd, 1);
                    }
                    else {
                        errno = 0;
                        long length = strtol(length_string, &endptr, 10);
			
                        if (errno == 0 && *endptr == '\0' && length > 4096) {
                            length = 4096;
                        }

                        if (errno != 0 || *endptr != '\0' || length <= 0 || length > 4096) {
                            send_error(client_fd, 1);
                        }
                        else {
                        pthread_mutex_lock(&file_list_lock);
                                    read_message((int)fd, client_fd, (int)length);
                                    pthread_mutex_unlock(&file_list_lock);
                        }
		            }
                }
            }
            else if(strcmp(message_type, "WR") == 0){
                char *first = strchr(message, '|');
                char *second = first ? strchr(first + 1, '|') : NULL;
                char *third = second ? strchr(second + 1, '|') : NULL;

                if (first == NULL || second == NULL || third == NULL) {
                    send_error(client_fd, 1);
                }
                else {
                    *first = '\0';
                    *second = '\0';
                    *third = '\0';

                    char *client_file_string = first + 1;
                    char *length_string = second + 1;
                    char *payload = third + 1;

                    char *endptr1;
                    errno = 0;
                    long client_file = strtol(client_file_string, &endptr1, 10);

                    bool invalid_client_file =
                        errno != 0 || *endptr1 != '\0' ||
                        client_file < 0 || client_file > 2147483647;

                    char *endptr2;
                    errno = 0;
                    long length = strtol(length_string, &endptr2, 10);

                    bool invalid_length =
                        errno != 0 || *endptr2 != '\0' || length < 0 || length > 4096;

                    if (invalid_client_file || invalid_length) {
                        send_error(client_fd, 1);
                    }
                    else {
                    pthread_mutex_lock(&file_list_lock);
                                write_message((int)client_file, client_fd, (int)length, payload);
                                pthread_mutex_unlock(&file_list_lock);
                    }
                }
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

static void release_client_files(int client_fd) {
	OpenFile *ptr = file_list;
	OpenFile *prev = NULL;
	while(ptr != NULL){
		OpenFile *next = ptr->next;
		if(ptr->client_fd == client_fd) {
			close(ptr->fd);
			if(prev == NULL){
				file_list = next;
			}
			else{
				prev->next = next;
			}
			free(ptr->filename);
			free(ptr);
		}
		else {
			prev = ptr;
		}
		ptr = next;
	}
}

static void *client_thread(void *arg){
	int client_fd = *(int *)arg;
	free(arg);

	receive_message(client_fd);

	pthread_mutex_lock(&file_list_lock);
	release_client_files(client_fd);
	pthread_mutex_unlock(&file_list_lock);

	close(client_fd);
	return NULL;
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

    signal(SIGPIPE, SIG_IGN);

    int server_fd = create_server_socket(argv[1]);

    while (true){//for multiple clients
        int client_fd = client_accept(server_fd);
	
	int *arg = malloc(sizeof(int));
	if(arg == NULL) {
		perror("malloc");
		close(client_fd);
		continue;
	}
	*arg = client_fd;
	pthread_t tid;
	if(pthread_create(&tid, NULL, client_thread, arg) != 0) {
		perror("pthread_create");
		free(arg);
		close(client_fd);
		continue;
	}
	pthread_detach(tid);
	continue;

        receive_message(client_fd);


        close(client_fd);
    }
    return 0;
}
