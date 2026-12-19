CC := $(CROSS_COMPILE)gcc

aesdsocket : aesdsocket.o
	$(CC) -o aesdsocket aesdsocket.o

aesdsocket.o : aesdsocket.c
	$(CC) -c aesdsocket.c


clean :
	rm -f aesdsocket aesdsocket.o
