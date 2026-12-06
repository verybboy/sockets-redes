#define _POSIX_C_SOURCE 200112L

#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <unistd.h>
#include <string.h>

#define PUERTO 10938

int main(int argc, char *argv[]) //argc - nº argumentos recibidos / argv[] - argumentos recibidos
{
    int s = -1; // Donde vamos a guardar el socket
    int resultado = EXIT_FAILURE; // Indica si el programa termina correctamente o no
    struct sockaddr_in direccion = {0}; // Almacenará la IP y puerto del servidor
    struct addrinfo hints = {0}, *res; // hints - Que dirección vamos a buscar / res - Almacena el resultado de la busqueda
    const char mensaje[] = "Hola servidor"; // 
    char respuesta[sizeof("Hola cliente")];
    size_t total = 0; // Número de bits enviados y recibidos
    int errcode; // Almancenará el código de error de la función getaddrinfo()
    //PRUEBA
    char prueba[] = {0};

    // Pide siempre 2 argumentos, el nombre del ejecutable y la dirección/nombre del servidor
    if (argc != 2) {
        fprintf(stderr, "Uso: %s <nombre o IP del servidor>\n", argv[0]);
        return EXIT_FAILURE;
    }

    s = socket(AF_INET, SOCK_STREAM, 0); //Iniciamos el socket con IPv4 (AF_INET) y TCP (SOCK_STREAM)
    if (s == -1) {
        perror("socket");
        goto cerrar;
    }

    /* Resolver el nombre o la IP como en el ejemplo del profesor. */
    // CONFIGURAMOS LAS BUSQUEDAS QUE QUEREMOS HACER Y HACEMOS LA BUSQUEDA
    hints.ai_family = AF_INET; // Que direcciones vamos a buscar en el servidor (IPv4)
    hints.ai_socktype = SOCK_STREAM; // Que tipo de comunicación vamos a buscar en el servidor (TCP)
    errcode = getaddrinfo(argv[1], NULL, &hints, &res); // argv[1] - Nombre del servidor / NULL - puerto pero no lo indicamos / &hints - Que caracteristicas buscamos / &res - Donde se guarda el resultado de la busqueda
    //Control de errores de getaddrinfo
    if (errcode != 0) {
        fprintf(stderr, "getaddrinfo: %s\n", gai_strerror(errcode));
        goto cerrar;
    }
    // CONFIGURAMOS LA DIRECCIÓN DEL SERVIDOR
    direccion.sin_family = AF_INET; //La ip que vamos a usar es IPv4
    direccion.sin_addr = ((struct sockaddr_in *)res->ai_addr)->sin_addr; //La dirección la que tenemos almacenada en la variable "res"
    direccion.sin_port = htons(PUERTO); //Y el puerto que hemos declarado como define, es el puerto del servidor al que nos vamos a conectar
    freeaddrinfo(res); //Liberamos la var "res" de los resultados de las busquedas

    // INTENTAMOS CONECTAR EL SOCKET AL SERVIDOR
    if (connect(s, (const struct sockaddr *)&direccion, sizeof(direccion)) == -1) { // s - Socket que hemos creado / &direccion - Dirección del servidor / sizeof(direccion) - Tamaño de la estructura de dirección
        perror("connect");
        goto cerrar;
    }
    printf("Conectado a %s:%d\n", argv[1], PUERTO); //Informamos por pantalla que nos hemos conectado

    //PRUEBA
    printf("Introduce un texto: ");
    fgets(prueba, sizeof(prueba), stdin);

    while (total < sizeof(prueba) - 1) { //Se utiliza un while porque send() no garantiza que todos los bytes se envíen en una única llamada / Por ejemplo primero envia "Hola" y luego "Mundo"
        ssize_t n = send(s, prueba + total, sizeof(prueba) - 1 - total, MSG_NOSIGNAL); 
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
    printf("Enviado: %s\n", prueba);

    /* Completar los envios parciales, sin transmitir el '\0' de C. */
    //Bucle para enviar el mensaje al servidor
    /*while (total < sizeof(mensaje) - 1) { //Se utiliza un while porque send() no garantiza que todos los bytes se envíen en una única llamada / Por ejemplo primero envia "Hola" y luego "Mundo"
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
    printf("Enviado: %s\n", mensaje);*/

    /* Reunir la respuesta de longitud conocida aunque llegue por partes. */
    //Bucle para recibir la respuesta del servidor
    total = 0;
    while (total < sizeof(respuesta) - 1) {
        ssize_t n = recv(s, respuesta + total, sizeof(respuesta) - 1 - total, 0);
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
