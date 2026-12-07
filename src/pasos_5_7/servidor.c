#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

#define PUERTO 10938
#define MAX_LINEA 516 /* Incluye los dos bytes de CR-LF. */
#define TAM_BUFFER 8192 /* Capacidad local, no limite del protocolo. Se reserva otro byte para '\0'. */

/* Devuelve los bytes hasta CR-LF CR-LF, 0 si faltan datos y -1 si hay error. */
static int validar_cabeceras(const char *peticion, size_t longitud)
{
    size_t inicio_linea = 0, i; //Donde comienza la linea actual y la posicion del caracter actual

    for (i = 0; i < longitud; i++) {

        //COMPROBAMOS SI ES RETORNO DE CARRO \r
        if (peticion[i] == '\r') {
            //Comprobamos si la linea no es más larga que 516 bytes (incluido CR-LF)
            if (i - inicio_linea + 2 > MAX_LINEA) {
                goto linea_larga;
            }
            //Si se cumple quiere decir que no hemos recibido salto de línea y volveremos a pedirlo en el siguiente recv
            if (i + 1 == longitud) {
                return 0; /* El LF puede llegar en el siguiente recv. */
            }
            //Si el siguiente caracter no es salto de linea, la delimitacion es incorrecta
            if (peticion[i + 1] != '\n') {
                goto delimitacion_incorrecta;
            }
            //Solo se cumple si el inicio de linea es un retorno de carro y no es la primera linea
            if (i == inicio_linea && inicio_linea > 0) {
                return (int)(i + 2); /* Los bytes posteriores no pertenecen a estas cabeceras. */
            }
            i++;
            inicio_linea = i + 1;
        //NO ES RETORNO DE CARRO
        } else {
            //Si no es retorno de carro y es salto de linea, MAL
            if (peticion[i] == '\n') {
                goto delimitacion_incorrecta;
            }
            /* Reservar dos bytes para el CR-LF, aunque todavia no haya llegado. */
            if (i - inicio_linea + 1 > MAX_LINEA - 2) {
                goto linea_larga;
            }
        }
    }
    return 0;

linea_larga:
    fprintf(stderr, "Una linea supera los %d bytes, incluido CR-LF.\n", MAX_LINEA);
    return -1;

delimitacion_incorrecta:
    fprintf(stderr, "Delimitacion incorrecta: se esperaba CR-LF.\n");
    return -1;
}

/* Interpretacion comun para TCP y UDP; la peticion original permanece intacta. */
static int interpretar_peticion(const char *peticion, size_t longitud, const char *protocolo)
{
    char copia[TAM_BUFFER + 1];
    char *linea, *fin_linea, *metodo, *recurso, *version;
    char *host = NULL, *conexion = NULL;

    memcpy(copia, peticion, longitud);
    copia[longitud] = '\0';
    linea = copia;
    //Apuntamos al primer CR-LF para separar la primera linea de las cabeceras
    fin_linea = strstr(linea, "\r\n");
    if (fin_linea == NULL) {
        goto incorrecta;
    }
    //Sustituimo el /r por \0
    *fin_linea = '\0';
    /* Separar los tres campos de la primera linea, sin validar todo el estandar HTTP. */
    metodo = strtok(linea, " \t");
    recurso = strtok(NULL, " \t");
    version = strtok(NULL, " \t");
    if (metodo == NULL || recurso == NULL || version == NULL) {
        goto incorrecta;
    }

    linea = fin_linea + 2;
    while (*linea != '\0') {
        char *valor, *fin_valor;

        fin_linea = strstr(linea, "\r\n");
        if (fin_linea == NULL) {
            goto incorrecta;
        }
        if (fin_linea == linea) {
            break;
        }
        *fin_linea = '\0';
        valor = strchr(linea, ':');
        if (valor == NULL || valor == linea) {
            goto incorrecta;
        }
        *valor++ = '\0';
        /* Quitar solo los espacios y tabuladores que rodean el valor. */
        while (*valor == ' ' || *valor == '\t') {
            valor++;
        }
        fin_valor = valor + strlen(valor);
        while (fin_valor > valor && (fin_valor[-1] == ' ' || fin_valor[-1] == '\t')) {
            *--fin_valor = '\0';
        }
        if (strcasecmp(linea, "Host") == 0) {
            host = valor;
        } else if (strcasecmp(linea, "Connection") == 0) {
            conexion = valor;
        }
        /* Las demas cabeceras se permiten sin utilizarlas todavia. */
        linea = fin_linea + 2;
    }
    printf("Protocolo: %s\nMetodo: %s\nRecurso: %s\nVersion HTTP: %s\n"
           "Host: %s\nConnection: %s\n", protocolo, metodo, recurso, version,
           host != NULL ? host : "(no indicado)", conexion != NULL ? conexion : "(no indicada)");
    return 1;

incorrecta:
    fprintf(stderr, "Peticion HTTP incorrecta: linea inicial o cabeceras no validas.\n");
    return 0;
}

static void atender_tcp(int sckt_tcp_cliente)
{
    char peticion[TAM_BUFFER + 1];
    size_t total = 0, enviados = 0;
    int longitud_cabeceras = 0;

    /* Acumular hasta CR-LF CR-LF, incluso si el delimitador llega dividido. */
    //Cuando se llegue al final de una linea se sale del while 
    while (longitud_cabeceras == 0) {
        ssize_t n;

        if (total == TAM_BUFFER) {
            fprintf(stderr, "[TCP] El buffer esta lleno antes de completar las cabeceras.\n");
            return;
        }
        n = recv(sckt_tcp_cliente, peticion + total, TAM_BUFFER - total, 0);
        if (n == -1) {
            if (errno == EINTR) {
                continue;
            }
            perror("recv TCP");
            return;
        }
        if (n == 0) {
            fprintf(stderr, "[TCP] El cliente cerro la conexion antes de completar las cabeceras.\n");
            return;
        }
        total += (size_t)n;
        peticion[total] = '\0';
        longitud_cabeceras = validar_cabeceras(peticion, total);
    }
    if (longitud_cabeceras == -1) {
        return;
    }
    /* Atender solo la primera peticion; las conexiones persistentes vendran despues. */
    total = (size_t)longitud_cabeceras;
    peticion[total] = '\0';
    if (!interpretar_peticion(peticion, total, "TCP")) {
        return;
    }
    printf("[TCP] Peticion recibida:\n%s", peticion);

    /* Devolver el mismo mensaje, completando los envios parciales. */
    while (enviados < total) {
        ssize_t n = send(sckt_tcp_cliente, peticion + enviados, total - enviados, MSG_NOSIGNAL);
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
        enviados += (size_t)n;
    }
    printf("[TCP] Eco enviado:\n%s", peticion);
}

static void atender_udp(int sckt_udp)
{
    struct sockaddr_in cliente = {0};
    socklen_t longitud_cliente = sizeof(cliente);
    char peticion[TAM_BUFFER + 1];
    ssize_t recibidos, enviados;
    int longitud_cabeceras;

    /* Recibir un datagrama y obtener la direccion y puerto del cliente.
     * MSG_TRUNC permite detectar si el datagrama no cabe en el buffer. */
    recibidos = recvfrom(sckt_udp, peticion, sizeof(peticion) - 1, MSG_TRUNC,
                         (struct sockaddr *)&cliente, &longitud_cliente);
    if (recibidos == -1) {
        perror("recvfrom UDP");
        return;
    }
    if ((size_t)recibidos > TAM_BUFFER) {
        fprintf(stderr, "[UDP] El datagrama no cabe en el buffer de %d bytes.\n", TAM_BUFFER);
        return;
    }
    peticion[recibidos] = '\0';
    longitud_cabeceras = validar_cabeceras(peticion, (size_t)recibidos);
    if (longitud_cabeceras == 0) {
        fprintf(stderr, "[UDP] El datagrama contiene una peticion incompleta.\n");
        return;
    }
    if (longitud_cabeceras == -1 || !interpretar_peticion(peticion, (size_t)longitud_cabeceras, "UDP")) {
        return;
    }
    printf("[UDP] Peticion recibida:\n%s", peticion);

    /* Devolver los mismos bytes, sin incluir el terminador anadido. */
    enviados = sendto(sckt_udp, peticion, (size_t)recibidos, 0,
                      (const struct sockaddr *)&cliente, longitud_cliente);
    if (enviados == -1) {
        perror("sendto UDP");
        return;
    }
    if (enviados != recibidos) {
        fprintf(stderr, "[UDP] Envio incompleto del datagrama.\n");
        return;
    }
    printf("[UDP] Eco enviado:\n%s", peticion);
}

int main(void)
{
    int sckt_tcp_escucha = -1, sckt_udp = -1;
    struct sockaddr_in direccion = {0};
    fd_set descriptores_lectura;
    int sckt_mayor;

    /* Crear los sockets TCP y UDP. */
    sckt_tcp_escucha = socket(AF_INET, SOCK_STREAM, 0);
    if (sckt_tcp_escucha == -1) {
        perror("socket TCP");
        goto cerrar;
    }
    sckt_udp = socket(AF_INET, SOCK_DGRAM, 0);
    if (sckt_udp == -1) {
        perror("socket UDP");
        goto cerrar;
    }

    /* Ambos protocolos utilizan la misma direccion y numero de puerto. */
    direccion.sin_family = AF_INET;
    direccion.sin_addr.s_addr = INADDR_ANY;
    direccion.sin_port = htons(PUERTO);
    if (bind(sckt_tcp_escucha, (const struct sockaddr *)&direccion, sizeof(direccion)) == -1) {
        perror("bind TCP");
        goto cerrar;
    }
    if (bind(sckt_udp, (const struct sockaddr *)&direccion, sizeof(direccion)) == -1) {
        perror("bind UDP");
        goto cerrar;
    }
    if (listen(sckt_tcp_escucha, 5) == -1) {
        perror("listen TCP");
        goto cerrar;
    }
    printf("Servidor TCP y UDP en 0.0.0.0:%d\n", PUERTO);

    //Obtenemos el descriptor de socket mayor para select
    if (sckt_tcp_escucha > sckt_udp) {
        sckt_mayor = sckt_tcp_escucha;
    } else {
        sckt_mayor = sckt_udp;
    }

    while (1) {
        /* select modifica el conjunto: reconstruirlo antes de cada espera. */
        FD_ZERO(&descriptores_lectura); //Vacia el conjunto de descriptores
        FD_SET(sckt_tcp_escucha, &descriptores_lectura); //Añade el socket TCP al conjunto
        FD_SET(sckt_udp, &descriptores_lectura); //Añade el socket UDP al conjunto
        if (select(sckt_mayor + 1, &descriptores_lectura, NULL, NULL, NULL) == -1) { //Se queda esperando hasta que haya actividad en alguno de los sockets
            if (errno == EINTR) {
                continue;
            }
            perror("select");
            goto cerrar;
        }

        if (FD_ISSET(sckt_tcp_escucha, &descriptores_lectura)) {
            int sckt_tcp_cliente;

            do {
                sckt_tcp_cliente = accept(sckt_tcp_escucha, NULL, NULL);
            } while (sckt_tcp_cliente == -1 && errno == EINTR);
            if (sckt_tcp_cliente == -1) {
                perror("accept TCP");
            } else {
                printf("[TCP] Cliente conectado.\n");
                atender_tcp(sckt_tcp_cliente);
                /* Cerrar solo la conexion; el socket de escucha sigue abierto. */
                if (close(sckt_tcp_cliente) == -1) {
                    perror("close conexion TCP");
                }
            }
        }

        /* Comprobacion independiente: ambos sockets pueden tener actividad. */
        if (FD_ISSET(sckt_udp, &descriptores_lectura)) {
            atender_udp(sckt_udp);
        }
    }

cerrar:
    if (sckt_udp != -1 && close(sckt_udp) == -1) {
        perror("close UDP");
    }
    if (sckt_tcp_escucha != -1 && close(sckt_tcp_escucha) == -1) {
        perror("close escucha TCP");
    }
    return EXIT_FAILURE;
}
