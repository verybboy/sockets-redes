#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

#define PUERTO 10938
#define TAM_BUFFER 1024

static void atender_tcp(int conexion)
{
    char mensaje[sizeof("Hola servidor")];
    size_t total = 0;

    /* Recibir el mensaje completo de longitud conocida, sin el '\0'. */
    while (total < sizeof(mensaje) - 1) {
        ssize_t n = recv(conexion, mensaje + total, sizeof(mensaje) - 1 - total, 0);
        if (n == -1) {
            if (errno == EINTR) {
                continue;
            }
            perror("recv TCP");
            return;
        }
        if (n == 0) {
            fprintf(stderr, "[TCP] El cliente cerro la conexion antes de completar el mensaje.\n");
            return;
        }
        total += (size_t)n;
    }
    mensaje[total] = '\0';
    printf("[TCP] Recibido: %s\n", mensaje);

    /* Devolver el mismo mensaje, completando los envios parciales. */
    total = 0;
    while (total < sizeof(mensaje) - 1) {
        ssize_t n = send(conexion, mensaje + total, sizeof(mensaje) - 1 - total, MSG_NOSIGNAL);
        if (n == -1) {
            if (errno == EINTR) {
                continue;
            }
            perror("send TCP");
            return;
        }
        if (n == 0) {
            fprintf(stderr, "[TCP] send no pudo avanzar.\n");
            return;
        }
        total += (size_t)n;
    }
    printf("[TCP] Enviado: %s\n", mensaje);
}

static void atender_udp(int s)
{
    struct sockaddr_in cliente = {0};
    socklen_t longitud_cliente = sizeof(cliente);
    char mensaje[TAM_BUFFER];
    ssize_t recibidos, enviados;

    /* Recibir un datagrama y obtener la direccion y puerto del cliente.
     * MSG_TRUNC permite detectar si el datagrama no cabe en el buffer. */
    recibidos = recvfrom(s, mensaje, sizeof(mensaje) - 1, MSG_TRUNC,
                         (struct sockaddr *)&cliente, &longitud_cliente);
    if (recibidos == -1) {
        perror("recvfrom UDP");
        return;
    }
    if ((size_t)recibidos >= sizeof(mensaje)) {
        fprintf(stderr, "[UDP] El datagrama recibido no cabe en el buffer.\n");
        return;
    }
    mensaje[recibidos] = '\0';
    printf("[UDP] Recibido: %s\n", mensaje);

    /* Devolver los mismos bytes, sin incluir el terminador anadido. */
    enviados = sendto(s, mensaje, (size_t)recibidos, 0,
                      (const struct sockaddr *)&cliente, longitud_cliente);
    if (enviados == -1) {
        perror("sendto UDP");
        return;
    }
    if (enviados != recibidos) {
        fprintf(stderr, "[UDP] Envio incompleto del datagrama.\n");
        return;
    }
    printf("[UDP] Enviado: %s\n", mensaje);
}

int main(void)
{
    int escucha = -1, s_UDP = -1;
    struct sockaddr_in direccion = {0};
    fd_set readmask;
    int s_mayor;

    /* Crear los sockets TCP y UDP. */
    escucha = socket(AF_INET, SOCK_STREAM, 0);
    if (escucha == -1) {
        perror("socket TCP");
        goto cerrar;
    }
    s_UDP = socket(AF_INET, SOCK_DGRAM, 0);
    if (s_UDP == -1) {
        perror("socket UDP");
        goto cerrar;
    }

    /* Ambos protocolos utilizan la misma direccion y numero de puerto. */
    direccion.sin_family = AF_INET;
    direccion.sin_addr.s_addr = INADDR_ANY;
    direccion.sin_port = htons(PUERTO);
    if (bind(escucha, (const struct sockaddr *)&direccion, sizeof(direccion)) == -1) {
        perror("bind TCP");
        goto cerrar;
    }
    if (bind(s_UDP, (const struct sockaddr *)&direccion, sizeof(direccion)) == -1) {
        perror("bind UDP");
        goto cerrar;
    }
    if (listen(escucha, 5) == -1) {
        perror("listen TCP");
        goto cerrar;
    }
    printf("Servidor TCP y UDP en 0.0.0.0:%d\n", PUERTO);

    //Obtenemos el descriptor de socket mayor para select
    if (escucha > s_UDP) {
    s_mayor = escucha;
    } else {
    s_mayor = s_UDP;
    }

    for (;;) {
        /* select modifica el conjunto: reconstruirlo antes de cada espera. */
        FD_ZERO(&readmask); //Vacia el conjunto de descriptores
        FD_SET(escucha, &readmask); //Añade el socket TCP al conjunto
        FD_SET(s_UDP, &readmask); //Añade el socket UDP al conjunto
        if (select(s_mayor + 1, &readmask, NULL, NULL, NULL) == -1) { //Se queda esperando hasta que haya actividad en alguno de los sockets
            if (errno == EINTR) {
                continue;
            }
            perror("select");
            goto cerrar;
        }

        if (FD_ISSET(escucha, &readmask)) {
            int conexion;

            do {
                conexion = accept(escucha, NULL, NULL);
            } while (conexion == -1 && errno == EINTR);
            if (conexion == -1) {
                perror("accept TCP");
            } else {
                printf("[TCP] Cliente conectado.\n");
                atender_tcp(conexion);
                /* Cerrar solo la conexion; el socket de escucha sigue abierto. */
                if (close(conexion) == -1) {
                    perror("close conexion TCP");
                }
            }
        }

        /* Comprobacion independiente: ambos sockets pueden tener actividad. */
        if (FD_ISSET(s_UDP, &readmask)) {
            atender_udp(s_UDP);
        }
    }

cerrar:
    if (s_UDP != -1 && close(s_UDP) == -1) {
        perror("close UDP");
    }
    if (escucha != -1 && close(escucha) == -1) {
        perror("close escucha TCP");
    }
    return EXIT_FAILURE;
}
