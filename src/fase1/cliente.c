#define _POSIX_C_SOURCE 200112L

#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define PUERTO 10938
#define TAM_BUFFER 1024

int main(int argc, char *argv[])
{
    int s = -1;
    int resultado = EXIT_FAILURE;
    int tipo;
    struct sockaddr_in direccion_local = {0}, direccion = {0};
    struct addrinfo hints = {0}, *res;
    const char mensaje[] = "Hola servidor";
    char respuesta[TAM_BUFFER];
    size_t total = 0;
    int errcode;

    if (argc != 3) {
        fprintf(stderr, "Uso: %s <nombre o IP del servidor> <TCP|UDP>\n", argv[0]);
        return EXIT_FAILURE;
    }
    if (strcmp(argv[2], "TCP") == 0) {
        tipo = SOCK_STREAM;
    } else if (strcmp(argv[2], "UDP") == 0) {
        tipo = SOCK_DGRAM;
    } else {
        fprintf(stderr, "Protocolo invalido: use TCP o UDP.\n");
        return EXIT_FAILURE;
    }

    /* Crear unicamente el socket del protocolo seleccionado. */
    s = socket(AF_INET, tipo, 0);
    if (s == -1) {
        perror("socket");
        goto cerrar;
    }

    if (tipo == SOCK_DGRAM) {
        /* El puerto 0 permite que el sistema asigne un puerto efimero. */
        direccion_local.sin_family = AF_INET;
        direccion_local.sin_addr.s_addr = INADDR_ANY;
        direccion_local.sin_port = htons(0);
        if (bind(s, (const struct sockaddr *)&direccion_local, sizeof(direccion_local)) == -1) {
            perror("bind");
            goto cerrar;
        }
    }

    /* Resolver el nombre o la IP como en los clientes basicos. */
    hints.ai_family = AF_INET;
    hints.ai_socktype = tipo;
    errcode = getaddrinfo(argv[1], NULL, &hints, &res);
    if (errcode != 0) {
        fprintf(stderr, "getaddrinfo: %s\n", gai_strerror(errcode));
        goto cerrar;
    }
    direccion.sin_family = AF_INET;
    direccion.sin_addr = ((struct sockaddr_in *)res->ai_addr)->sin_addr;
    direccion.sin_port = htons(PUERTO);
    freeaddrinfo(res);

    if (tipo == SOCK_STREAM) {
        if (connect(s, (const struct sockaddr *)&direccion, sizeof(direccion)) == -1) {
            perror("connect");
            goto cerrar;
        }
        printf("[TCP] Conectado a %s:%d\n", argv[1], PUERTO);

        /* Completar los envios parciales, sin transmitir el '\0' de C. */
        while (total < sizeof(mensaje) - 1) {
            ssize_t n = send(s, mensaje + total, sizeof(mensaje) - 1 - total, MSG_NOSIGNAL);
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
        printf("[TCP] Enviado: %s\n", mensaje);

        /* El eco tiene la misma longitud que el mensaje enviado. */
        total = 0;
        while (total < sizeof(mensaje) - 1) {
            ssize_t n = recv(s, respuesta + total, sizeof(mensaje) - 1 - total, 0);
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
    } else {
        ssize_t enviados, recibidos;

        /* Enviar un unico datagrama, sin el '\0' de C. */
        enviados = sendto(s, mensaje, sizeof(mensaje) - 1, 0,
                          (const struct sockaddr *)&direccion, sizeof(direccion));
        if (enviados == -1) {
            perror("sendto");
            goto cerrar;
        }
        if ((size_t)enviados != sizeof(mensaje) - 1) {
            fprintf(stderr, "Envio incompleto del datagrama.\n");
            goto cerrar;
        }
        printf("[UDP] Enviado a %s:%d: %s\n", argv[1], PUERTO, mensaje);

        /* Esperar la respuesta; MSG_TRUNC permite detectar si no cabe. */
        recibidos = recvfrom(s, respuesta, sizeof(respuesta) - 1, MSG_TRUNC, NULL, NULL);
        if (recibidos == -1) {
            perror("recvfrom");
            goto cerrar;
        }
        if ((size_t)recibidos >= sizeof(respuesta)) {
            fprintf(stderr, "El datagrama recibido no cabe en el buffer.\n");
            goto cerrar;
        }
        respuesta[recibidos] = '\0';
    }
    printf("[%s] Recibido: %s\n", argv[2], respuesta);
    resultado = EXIT_SUCCESS;

cerrar:
    if (s != -1 && close(s) == -1) {
        perror("close");
        resultado = EXIT_FAILURE;
    }
    return resultado;
}
