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
#define MAX_LINEA 516 /* Incluye los dos bytes de CR-LF. */
#define TAM_BUFFER 8192 /* Capacidad local, no limite del protocolo. Se reserva otro byte para '\0'. */

int main(int argc, char *argv[])
{
    int sckt_cliente = -1;
    int resultado = EXIT_FAILURE;
    int tipo;
    struct sockaddr_in direccion_local = {0}, direccion = {0};
    struct addrinfo hints = {0}, *res;
    char peticion[TAM_BUFFER + 1], respuesta[TAM_BUFFER + 1];
    size_t longitud_peticion;
    size_t total = 0;
    int errcode, longitud;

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

    /* La linea Host ocupa seis bytes de prefijo y otros dos de CR-LF. */
    if (strlen(argv[1]) > MAX_LINEA - 8) {
        fprintf(stderr, "La linea Host supera los %d bytes, incluido CR-LF.\n", MAX_LINEA);
        return EXIT_FAILURE;
    }
    longitud = snprintf(peticion, sizeof(peticion),
                        "GET /index.html HTTP/1.1\r\n"
                        "Host: %s\r\n"
                        "Connection: close\r\n\r\n", argv[1]);
    if (longitud < 0 || (size_t)longitud >= sizeof(peticion)) {
        fprintf(stderr, "No se pudo construir la peticion HTTP.\n");
        return EXIT_FAILURE;
    }
    longitud_peticion = (size_t)longitud;

    /* Crear unicamente el socket del protocolo seleccionado. */
    sckt_cliente = socket(AF_INET, tipo, 0);
    if (sckt_cliente == -1) {
        perror("socket");
        goto cerrar;
    }

    if (tipo == SOCK_DGRAM) {
        /* El puerto 0 permite que el sistema asigne un puerto efimero. */
        direccion_local.sin_family = AF_INET;
        direccion_local.sin_addr.s_addr = INADDR_ANY;
        direccion_local.sin_port = htons(0);
        if (bind(sckt_cliente, (const struct sockaddr *)&direccion_local, sizeof(direccion_local)) == -1) {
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
        if (connect(sckt_cliente, (const struct sockaddr *)&direccion, sizeof(direccion)) == -1) {
            perror("connect");
            goto cerrar;
        }
        printf("[TCP] Conectado a %s:%d\n", argv[1], PUERTO);

        /* Completar los envios parciales, sin transmitir el '\0' de C. */
        while (total < longitud_peticion) {
            ssize_t n = send(sckt_cliente, peticion + total, longitud_peticion - total, MSG_NOSIGNAL);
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
        printf("[TCP] Peticion HTTP enviada:\n%s", peticion);

        /* Reunir el eco hasta CR-LF CR-LF, aunque llegue dividido. */
        total = 0;
        respuesta[0] = '\0';
        while (strstr(respuesta, "\r\n\r\n") == NULL) {
            ssize_t n;

            if (total == TAM_BUFFER) {
                fprintf(stderr, "El buffer esta lleno antes de completar las cabeceras del eco.\n");
                goto cerrar;
            }
            n = recv(sckt_cliente, respuesta + total, TAM_BUFFER - total, 0);
            if (n == -1) {
                if (errno == EINTR) {
                    continue;
                }
                perror("recv");
                goto cerrar;
            }
            if (n == 0) {
                fprintf(stderr, "El servidor cerro la conexion antes de completar las cabeceras del eco.\n");
                goto cerrar;
            }
            total += (size_t)n;
            respuesta[total] = '\0';
        }
    } else {
        ssize_t enviados, recibidos;

        /* Enviar un unico datagrama, sin el '\0' de C. */
        enviados = sendto(sckt_cliente, peticion, longitud_peticion, 0,
                          (const struct sockaddr *)&direccion, sizeof(direccion));
        if (enviados == -1) {
            perror("sendto");
            goto cerrar;
        }
        if ((size_t)enviados != longitud_peticion) {
            fprintf(stderr, "Envio incompleto del datagrama.\n");
            goto cerrar;
        }
        printf("[UDP] Peticion HTTP enviada a %s:%d:\n%s", argv[1], PUERTO, peticion);

        /* Esperar la respuesta; MSG_TRUNC permite detectar si no cabe. */
        recibidos = recvfrom(sckt_cliente, respuesta, sizeof(respuesta) - 1, MSG_TRUNC, NULL, NULL);
        if (recibidos == -1) {
            perror("recvfrom");
            goto cerrar;
        }
        if ((size_t)recibidos > TAM_BUFFER) {
            fprintf(stderr, "El eco UDP no cabe en el buffer de %d bytes.\n", TAM_BUFFER);
            goto cerrar;
        }
        respuesta[recibidos] = '\0';
        if (strstr(respuesta, "\r\n\r\n") == NULL) {
            fprintf(stderr, "El datagrama contiene un eco HTTP incompleto.\n");
            goto cerrar;
        }
    }
    printf("[%s] Eco HTTP recibido:\n%s", argv[2], respuesta);
    resultado = EXIT_SUCCESS;

cerrar:
    if (sckt_cliente != -1 && close(sckt_cliente) == -1) {
        perror("close");
        resultado = EXIT_FAILURE;
    }
    return resultado;
}
