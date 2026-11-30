#define _POSIX_C_SOURCE 200112L

#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <unistd.h>

#define PUERTO 10938

int main(int argc, char *argv[])
{
    int s = -1;
    int resultado = EXIT_FAILURE;
    struct sockaddr_in direccion = {0};
    struct addrinfo hints = {0}, *res;
    const char mensaje[] = "Hola servidor";
    char respuesta[sizeof("Hola cliente")];
    size_t total = 0;
    int errcode;

    if (argc != 2) {
        fprintf(stderr, "Uso: %s <nombre o IP del servidor>\n", argv[0]);
        return EXIT_FAILURE;
    }

    s = socket(AF_INET, SOCK_STREAM, 0);
    if (s == -1) {
        perror("socket");
        goto cerrar;
    }

    /* Resolver el nombre o la IP como en el ejemplo del profesor. */
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    errcode = getaddrinfo(argv[1], NULL, &hints, &res);
    if (errcode != 0) {
        fprintf(stderr, "getaddrinfo: %s\n", gai_strerror(errcode));
        goto cerrar;
    }
    direccion.sin_family = AF_INET;
    direccion.sin_addr = ((struct sockaddr_in *)res->ai_addr)->sin_addr;
    direccion.sin_port = htons(PUERTO);
    freeaddrinfo(res);

    if (connect(s, (const struct sockaddr *)&direccion,
                sizeof(direccion)) == -1) {
        perror("connect");
        goto cerrar;
    }
    printf("Conectado a %s:%d\n", argv[1], PUERTO);

    /* Completar los envios parciales, sin transmitir el '\0' de C. */
    while (total < sizeof(mensaje) - 1) {
        ssize_t n = send(s, mensaje + total,
                         sizeof(mensaje) - 1 - total, MSG_NOSIGNAL);
        if (n == -1) {
            if (errno == EINTR) {
                continue;
            }
            perror("send");
            goto cerrar;
        }
        if (n == 0) {
            fprintf(stderr, "send no pudo avanzar.\n");
            goto cerrar;
        }
        total += (size_t)n;
    }
    printf("Enviado: %s\n", mensaje);

    /* Reunir la respuesta de longitud conocida aunque llegue por partes. */
    total = 0;
    while (total < sizeof(respuesta) - 1) {
        ssize_t n = recv(s, respuesta + total,
                         sizeof(respuesta) - 1 - total, 0);
        if (n == -1) {
            if (errno == EINTR) {
                continue;
            }
            perror("recv");
            goto cerrar;
        }
        if (n == 0) {
            fprintf(stderr, "El servidor cerro la conexion antes de completar la respuesta.\n");
            goto cerrar;
        }
        total += (size_t)n;
    }
    respuesta[total] = '\0';
    printf("Recibido: %s\n", respuesta);
    resultado = EXIT_SUCCESS;

cerrar:
    if (s != -1 && close(s) == -1) {
        perror("close");
        resultado = EXIT_FAILURE;
    }
    return resultado;
}
