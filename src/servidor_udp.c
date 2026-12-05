#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <unistd.h>

#define PUERTO 10938
#define TAM_BUFFER 1024

int main(void)
{
    int s = -1;
    int resultado = EXIT_FAILURE;
    struct sockaddr_in direccion = {0}, cliente = {0};
    socklen_t longitud_cliente = sizeof(cliente);
    char mensaje[TAM_BUFFER];
    ssize_t recibidos, enviados;

    /* Crear un socket UDP e inicializar la direccion local IPv4. */
    s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s == -1) {
        perror("socket");
        goto cerrar;
    }
    direccion.sin_family = AF_INET;
    direccion.sin_addr.s_addr = INADDR_ANY;
    direccion.sin_port = htons(PUERTO);

    if (bind(s, (const struct sockaddr *)&direccion,
             sizeof(direccion)) == -1) {
        perror("bind");
        goto cerrar;
    }
    printf("Esperando un datagrama en 0.0.0.0:%d\n", PUERTO);

    /* Recibir un datagrama y obtener la direccion y puerto del cliente.
     * MSG_TRUNC permite detectar si el datagrama no cabe en el buffer. */
    recibidos = recvfrom(s, mensaje, sizeof(mensaje) - 1, MSG_TRUNC,
                         (struct sockaddr *)&cliente, &longitud_cliente);
    if (recibidos == -1) {
        perror("recvfrom");
        goto cerrar;
    }
    if ((size_t)recibidos >= sizeof(mensaje)) {
        fprintf(stderr, "El datagrama recibido no cabe en el buffer.\n");
        goto cerrar;
    }
    mensaje[recibidos] = '\0';
    printf("Recibido: %s\n", mensaje);

    /* Devolver los mismos bytes, sin incluir el terminador anadido. */
    enviados = sendto(s, mensaje, (size_t)recibidos, 0,
                      (const struct sockaddr *)&cliente, longitud_cliente);
    if (enviados == -1) {
        perror("sendto");
        goto cerrar;
    }
    if (enviados != recibidos) {
        fprintf(stderr, "Envio incompleto del datagrama.\n");
        goto cerrar;
    }
    printf("Enviado: %s\n", mensaje);
    resultado = EXIT_SUCCESS;

cerrar:
    /* Cerrar el socket tambien cuando se produce un error. */
    if (s != -1 && close(s) == -1) {
        perror("close");
        resultado = EXIT_FAILURE;
    }
    return resultado;
}
