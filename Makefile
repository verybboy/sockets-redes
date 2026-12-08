CC = gcc

.PHONY: all clean

all: servidor cliente

servidor: src/servidor.c
	$(CC) src/servidor.c -o servidor

cliente: src/cliente.c
	$(CC) src/cliente.c -o cliente

clean:
	rm -f servidor cliente
