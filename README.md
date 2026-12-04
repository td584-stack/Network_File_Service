# Network_File_Service

Assignment 4: Network_File_Service

Mark Filip: mf1185

Tinson Dong: td584

# Test Plan:

Building and Running:

make
./nfsd <port> <directory>

The server checks that the port is a number between 1 and 65535 and that the dir exists. Then changes into that directory.

Conurrency
nfsd supports multiple concurrent clients, and each client can have multiple files open at once.

Design:
Threads-
  main accepts connections in a loop. Each accepted socket is passed to a new detatched thread running    client_thread().
  That thread runs receive_message() until the client disconnects or sends an unrecoverable malformed     message, releases every file the client still has open, and closes the socket.
  Files are released before the socket is closed. A new client that is given the same socket number       therefore can never inherit the old client's open files.

Shared state and locking-
  All open files from all clients are kept in one linked list, file_list, of OpenFile entries.
  it hold:
  the server socket (client_fd)
  the descriptor number the client chose (client_file)
  the real file descriptor on the server (fd)
  the mode (R or W)
  the file name

One mutex, file_list_lock, protects the list. Opening a file that someone has open for writing fails with 14.
Opening for writing a file that someone has open for reading fails with 13.
Any number of clients may have a file open for reading at the same time.

Each client has a 4096-byte receive buffer. Bytes are appended on every recv(). A message that has only partly arrived stays in the buffer until the rest comes in. A single recv() can contain serveral messages, part of 1, or both.
Safety:
The 3rd byte of every message must be | this rejects messages like LIX|
Most messages are complete once the expected number of | characters arrive.
WR is parsed by its length field.
A WR too large to fit in the receive buffer is handled by large_write().
Leading newline and carriage-return characters are skipped, so the server can be tested interactively with nc.

SIGPIPE is ignored. A client that disconnects while the server is sending to it does not kill the server.
All replies are sent with send_all(), which retries until every byte has been sent.

Error codes:
00  Unknown error
01  Improper message
10  Unknown file related error
11  File not found
12  File is not open
13  File is open for reading
14  File is open for writing


TESTING

We tested with nc acting as the client. No seperate test program.

make
./nfsd 15000 directory

In another terminal:
nc localhost 15000

Type one message per line. The newline is ignored by the server.
