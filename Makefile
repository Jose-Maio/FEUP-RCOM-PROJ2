CC = gcc
CFLAGS = -std=c11 -Wall -Wextra -Wpedantic -O2

.PHONY: all clean

all: download

download: download.c
	$(CC) $(CFLAGS) download.c -o download

clean:
	rm -f download
