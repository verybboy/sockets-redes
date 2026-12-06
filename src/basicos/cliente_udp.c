#define _POSIX_C_SOURCE 200112L

#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <unistd.h>

#define PUERTO 10938
#define TAM_BUFFER 1024

int main(int argc, char *argv[])
{
    int s = -1;
    int resultado = EXIT_FAILURE;
    struct sockaddr_in direccion_local = {0}, direccion = {0};
    struct addrinfo hints = {0}, *res;
    const char mensaje[] = "Hola servidor";
    char respuesta[TAM_BUFFER];
    ssize_t enviados, recibidos;
    int errcode;

    if (argc != 2) {
        fprintf(stderr, "Uso: %s <nombre o IP del servidor>\n", argv[0]);
        return EXIT_FAILURE;
    }

    s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s == -1) {
        perror("socket");
        goto cerrar;
    }

    /* El puerto 0 permite que el sistema asigne un puerto efimero. */
    direccion_local.sin_family = AF_INET;
    direccion_local.sin_addr.s_addr = INADDR_ANY;
    direccion_local.sin_port = htons(0);
    if (bind(s, (const struct sockaddr *)&direccion_local, sizeof(direccion_local)) == -1) {
        perror("bind");
        goto cerrar;
    }

    /* Resolver el nombre o la IP como en el cliente TCP. */
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    errcode = getaddrinfo(argv[1], NULL, &hints, &res);
    if (errcode != 0) {
        fprintf(stderr, "getaddrinfo: %s\n", gai_strerror(errcode));
        goto cerrar;
    }
    direccion.sin_family = AF_INET;
    direccion.sin_addr = ((struct sockaddr_in *)res->ai_addr)->sin_addr;
    direccion.sin_port = htons(PUERTO);
    freeaddrinfo(res);

    /* Enviar un unico datagrama, sin el '\0' de C. */
    enviados = sendto(s, mensaje, sizeof(mensaje) - 1, 0, (const struct sockaddr *)&direccion, sizeof(direccion)); //Necesitamos especificar la dirección del servidor al que queremos enviar el datagrama porque no hay una conexión establecida como en TCP
    if (enviados == -1) {
        perror("sendto");
        goto cerrar;
    }
    if ((size_t)enviados != sizeof(mensaje) - 1) {
        fprintf(stderr, "Envio incompleto del datagrama.\n");
        goto cerrar;
    }
    printf("Enviado a %s:%d: %s\n", argv[1], PUERTO, mensaje);

    /* Esperar la respuesta; MSG_TRUNC permite detectar si no cabe. */
    recibidos = recvfrom(s, respuesta, sizeof(respuesta) - 1, MSG_TRUNC,NULL, NULL); //Respuesta es el buffer donde se almacenará el datagrama recibido
    if (recibidos == -1) {
        perror("recvfrom");
        goto cerrar;
    }
    if ((size_t)recibidos >= sizeof(respuesta)) {
        fprintf(stderr, "El datagrama recibido no cabe en el buffer.\n");
        goto cerrar;
    }
    respuesta[recibidos] = '\0';
    printf("Recibido: %s\n", respuesta);
    resultado = EXIT_SUCCESS;

cerrar:
    if (s != -1 && close(s) == -1) {
        perror("close");
        resultado = EXIT_FAILURE;
    }
    return resultado;
}
