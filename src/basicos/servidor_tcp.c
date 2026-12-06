#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <unistd.h>

#define PUERTO 10938

int main(void)
{
    int escucha = -1, conexion = -1; 
    int resultado = EXIT_FAILURE;
    struct sockaddr_in direccion = {0};
    char mensaje[sizeof("Hola servidor")];
    const char respuesta[] = "Hola cliente";
    size_t total = 0;

    /* Crear un socket TCP e inicializar la direccion local IPv4. */
    escucha = socket(AF_INET, SOCK_STREAM, 0);
    if (escucha == -1) {
        perror("socket");
        goto cerrar;
    }

    direccion.sin_family = AF_INET;
    direccion.sin_addr.s_addr = INADDR_ANY;
    direccion.sin_port = htons(PUERTO);

    if (bind(escucha, (const struct sockaddr *)&direccion, sizeof(direccion)) == -1) {
        perror("bind");
        goto cerrar;
    }
    if (listen(escucha, 1) == -1) { //Solo acepta una conexión entrante
        perror("listen");
        goto cerrar;
    }
    printf("Escuchando en 0.0.0.0:%d\n", PUERTO);

    /* Aceptar una unica conexion. */
    do {
        conexion = accept(escucha, NULL, NULL); //Esta línea es bloqueante, se queda esperando hasta que un cliente se conecte y crea un socket para esa conexión
    } while (conexion == -1 && errno == EINTR);
    if (conexion == -1) {
        perror("accept");
        goto cerrar;
    }
    printf("Cliente conectado.\n");

    /* Recibir el mensaje completo de longitud conocida, sin el '\0'. */
    while (total < sizeof(mensaje) - 1) {
        ssize_t n = recv(conexion, mensaje + total, sizeof(mensaje) - 1 - total, 0);
        if (n == -1) {
            if (errno == EINTR) {
                continue;
            }
            perror("recv");
            goto cerrar;
        }
        if (n == 0) {
            fprintf(stderr, "El cliente cerro la conexion antes de completar el mensaje.\n");
            goto cerrar;
        }
        total += (size_t)n;
    }
    mensaje[total] = '\0';
    printf("Recibido: %s\n", mensaje);

    /* Completar los envios parciales; evitar SIGPIPE si el cliente cierra. */
    total = 0;
    while (total < sizeof(respuesta) - 1) {
        ssize_t n = send(conexion, respuesta + total, sizeof(respuesta) - 1 - total, MSG_NOSIGNAL);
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
    printf("Enviado: %s\n", respuesta);
    resultado = EXIT_SUCCESS;

cerrar:
    /* Cerrar los sockets abiertos, tambien cuando se produce un error. */
    if (conexion != -1 && close(conexion) == -1) {
        perror("close conexion");
        resultado = EXIT_FAILURE;
    }
    if (escucha != -1 && close(escucha) == -1) {
        perror("close escucha");
        resultado = EXIT_FAILURE;
    }
    return resultado;
}
