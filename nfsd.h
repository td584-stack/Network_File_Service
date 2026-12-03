#ifndef _NFSD_H
#define _NFSD_H

int create_server_socket(char *port);
int client_accept(int server_fd);

#endif
