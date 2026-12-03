CC = gcc
CFLAGS = -Wall -Wextra -std=c99 -D_DEFAULT_SOURCE -g
LDFLAGS = -pthread

nfsd: nfsd.c
	$(CC) $(CFLAGS) nfsd.c -o nfsd $(LDFLAGS)

clean:
	rm -f nfsd