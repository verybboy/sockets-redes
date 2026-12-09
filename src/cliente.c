/*
** Fichero: cliente.c
** Autor:
** Mario Herrero García DNI 70910938Y
*/

#define _POSIX_C_SOURCE 200112L

#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#define PUERTO 10938
#define TIEMPO_ESPERA_CIERRE_TCP 10 // Limite de seguridad, superior al timeout del servidor
#define TIEMPO_ESPERA_UDP 6
#define MAX_INTENTOS_UDP 5
#define TAM_BUFFER 65507 // Limite del mensaje completo; el terminador '\0' se reserva aparte

static volatile sig_atomic_t alarma_expirada = 0;

// El manejador solo marca la expiracion; los mensajes se muestran en main
static void atender_alarma(int senal)
{
    (void)senal;
    alarma_expirada = 1;
}

// Se usa tras bind en UDP y tras connect en TCP, cuando ya existe un puerto local
static int preparar_salida(int sckt_cliente, struct sockaddr_in *direccion_local)
{
    socklen_t longitud_local = sizeof(*direccion_local);
    char nombre_salida[16]; // Hasta cinco cifras de puerto, .txt y el terminador
    FILE *fichero_salida;

    if (getsockname(sckt_cliente, (struct sockaddr *)direccion_local, &longitud_local) == -1) {
        perror("getsockname");
        return 0;
    }
    snprintf(nombre_salida, sizeof(nombre_salida), "%u.txt", (unsigned)ntohs(direccion_local->sin_port));
    // Vaciar las dos salidas antes de asociarlas al fichero de la nueva conexion.
    if (fflush(stdout) == EOF || fflush(stderr) == EOF) {
        perror("fflush salida");
        return 0;
    }
    fichero_salida = fopen(nombre_salida, "a"); // Conservar los datos si se reutiliza el puerto
    if (fichero_salida == NULL) {
        perror(nombre_salida);
        return 0;
    }
    // Reutilizar todos los printf, fprintf, perror y fwrite existentes
    if (dup2(fileno(fichero_salida), STDOUT_FILENO) == -1 ||
        dup2(fileno(fichero_salida), STDERR_FILENO) == -1) {
        perror("dup2 salida");
        fclose(fichero_salida);
        return 0;
    }
    if (fclose(fichero_salida) == EOF) {
        perror("fclose salida");
        return 0;
    }
    printf("Puerto efimero del cliente: %u\n", (unsigned)ntohs(direccion_local->sin_port));
    return 1;
}

// Compartir la creacion inicial y las reconexiones TCP, sin duplicar su limpieza.
static int establecer_conexion_tcp(const struct sockaddr_in *direccion,
                                   struct sockaddr_in *direccion_local, const char *nombre_servidor)
{
    int sckt_conexion = socket(AF_INET, SOCK_STREAM, 0);

    if (sckt_conexion == -1) {
        perror("socket TCP");
        return -1;
    }
    if (connect(sckt_conexion, (const struct sockaddr *)direccion, sizeof(*direccion)) == -1) {
        perror("connect");
        goto cerrar;
    }
    if (!preparar_salida(sckt_conexion, direccion_local)) {
        goto cerrar;
    }
    printf("[TCP] Conectado a %s:%d\n", nombre_servidor, PUERTO);
    return sckt_conexion;

cerrar:
    if (close(sckt_conexion) == -1) {
        perror("close conexion TCP");
    }
    return -1;
}

// Igual que en el servidor: bytes hasta CR-LF CR-LF, 0 si faltan datos y -1 si hay error
static int validar_cabeceras(const char *respuesta, size_t longitud)
{
    size_t inicio_linea = 0, i;

    for (i = 0; i < longitud; i++) {
        if (respuesta[i] == '\r') {
            if (i + 1 == longitud) {
                return 0;
            }
            if (respuesta[i + 1] != '\n') {
                goto delimitacion_incorrecta;
            }
            if (i == inicio_linea && inicio_linea > 0) {
                return (int)(i + 2);
            }
            i++;
            inicio_linea = i + 1;
        } else {
            if (respuesta[i] == '\n') {
                goto delimitacion_incorrecta;
            }
        }
    }
    return 0;

delimitacion_incorrecta:
    fprintf(stderr, "Las cabeceras de respuesta deben terminar con CR-LF.\n");
    return -1;
}

// Interpretar las cabeceras una sola vez, tanto para TCP como para UDP
static int interpretar_respuesta(const char *respuesta, size_t longitud_cabeceras,
                                size_t *longitud_contenido, int *cerrar_conexion)
{
    char copia[TAM_BUFFER + 1];
    char *linea, *fin_linea, *version, *codigo_estado, *descripcion_estado;
    char *servidor = NULL, *conexion = NULL, *cabecera_keep_alive = NULL;
    int longitud_encontrada = 0;

    memcpy(copia, respuesta, longitud_cabeceras);
    copia[longitud_cabeceras] = '\0';
    linea = copia;
    fin_linea = strstr(linea, "\r\n");
    if (fin_linea == NULL) {
        goto incorrecta;
    }
    *fin_linea = '\0';
    version = strtok(linea, " \t");
    codigo_estado = strtok(NULL, " \t");
    // La descripcion ocupa el resto de la linea y puede contener espacios
    descripcion_estado = strtok(NULL, "\r\n");
    if (version == NULL || codigo_estado == NULL || descripcion_estado == NULL) {
        goto incorrecta;
    }
    while (*descripcion_estado == ' ' || *descripcion_estado == '\t') {
        descripcion_estado++;
    }
    if (*descripcion_estado == '\0') {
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
        while (*valor == ' ' || *valor == '\t') {
            valor++;
        }
        fin_valor = valor + strlen(valor);
        while (fin_valor > valor && (fin_valor[-1] == ' ' || fin_valor[-1] == '\t')) {
            *--fin_valor = '\0';
        }
        if (strcasecmp(linea, "Server") == 0) {
            servidor = valor;
        } else if (strcasecmp(linea, "Connection") == 0) {
            conexion = valor;
        } else if (strcasecmp(linea, "Keep-Alive") == 0) {
            cabecera_keep_alive = valor;
        } else if (strcasecmp(linea, "Content-Length") == 0) {
            char *fin_numero;
            unsigned long valor_longitud;

            if (*valor < '0' || *valor > '9') {
                goto longitud_incorrecta;
            }
            errno = 0;
            valor_longitud = strtoul(valor, &fin_numero, 10);
            if (errno == ERANGE || *fin_numero != '\0' ||
                valor_longitud > TAM_BUFFER - longitud_cabeceras) {
                goto longitud_incorrecta;
            }
            *longitud_contenido = (size_t)valor_longitud;
            longitud_encontrada = 1;
        }

        linea = fin_linea + 2;
    }
    if (!longitud_encontrada) {
        fprintf(stderr, "La respuesta no incluye Content-Length.\n");
        return 0;
    }
    *cerrar_conexion = (conexion != NULL && strcasecmp(conexion, "close") == 0) ||
                       strcmp(codigo_estado, "501") == 0;
    printf("Version HTTP: %s\nCodigo de estado: %s\nEstado: %s\nServer: %s\nConnection: %s\n",
           version, codigo_estado, descripcion_estado,
           servidor != NULL ? servidor : "(no indicado)", conexion != NULL ? conexion : "(no indicada)");
    if (cabecera_keep_alive != NULL) {
        printf("Keep-Alive: %s\n", cabecera_keep_alive);
    }
    printf("Content-Length: %zu\n", *longitud_contenido);
    return 1;

longitud_incorrecta:
    fprintf(stderr, "Content-Length no es valido o el cuerpo no cabe en el buffer.\n");
    return 0;

incorrecta:
    fprintf(stderr, "Respuesta HTTP incorrecta: linea de estado o cabeceras no validas.\n");
    return 0;
}

int main(int argc, char *argv[])
{
    int sckt_cliente = -1;
    int resultado = EXIT_FAILURE;
    FILE *fichero_ordenes = NULL;
    int salida_abierta = 0;
    int tipo;
    struct sockaddr_in direccion_local = {0}, direccion = {0};
    struct addrinfo hints = {0}, *res;
    struct sigaction accion_alarma = {0};
    char peticion[TAM_BUFFER + 1], respuesta[TAM_BUFFER + 1];
    char orden[TAM_BUFFER + 1], *metodo, *recurso, *indicador;
    size_t longitud_peticion, longitud_contenido, longitud_respuesta;
    size_t total = 0;
    int errcode, longitud, longitud_cabeceras = 0, cerrar_peticion, cerrar_respuesta;

    if (argc != 4) {
        fprintf(stderr, "Uso: %s <nombre o IP del servidor> <TCP|UDP> <fichero de ordenes>\n", argv[0]);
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

    fichero_ordenes = fopen(argv[3], "r");
    if (fichero_ordenes == NULL) {
        perror(argv[3]);
        goto cerrar;
    }
    if (tipo == SOCK_DGRAM) {
        // El socket UDP se conserva durante toda la lectura del fichero.
        sckt_cliente = socket(AF_INET, tipo, 0);
        if (sckt_cliente == -1) {
            perror("socket");
            goto cerrar;
        }
        // Sin SA_RESTART, SIGALRM puede interrumpir recvfrom
        accion_alarma.sa_handler = atender_alarma;
        sigemptyset(&accion_alarma.sa_mask);
        accion_alarma.sa_flags = 0;
        if (sigaction(SIGALRM, &accion_alarma, NULL) == -1) {
            perror("sigaction SIGALRM");
            goto cerrar;
        }
        // El puerto 0 permite que el sistema asigne un puerto efimero
        direccion_local.sin_family = AF_INET;
        direccion_local.sin_addr.s_addr = INADDR_ANY;
        direccion_local.sin_port = htons(0);
        if (bind(sckt_cliente, (const struct sockaddr *)&direccion_local, sizeof(direccion_local)) == -1) {
            perror("bind");
            goto cerrar;
        }
        if (!preparar_salida(sckt_cliente, &direccion_local)) {
            goto cerrar;
        }
        salida_abierta = 1;
    }

    // Resolver el nombre o la IP como en los clientes basicos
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
        sckt_cliente = establecer_conexion_tcp(&direccion, &direccion_local, argv[1]);
        if (sckt_cliente == -1) {
            goto cerrar;
        }
        salida_abierta = 1;
    }

    while (1) {
        resultado = EXIT_FAILURE;
        total = 0;
        longitud_cabeceras = 0;
        if (fgets(orden, sizeof(orden), fichero_ordenes) == NULL) {
            if (ferror(fichero_ordenes)) {
                perror("fgets");
                goto cerrar;
            }
            if (tipo == SOCK_STREAM && sckt_cliente != -1) {
                struct timeval tiempo_espera = {TIEMPO_ESPERA_CIERRE_TCP, 0};
                ssize_t recibidos;

                // Todas las respuestas estan completas; ahora solo esperamos el cierre real.
                if (setsockopt(sckt_cliente, SOL_SOCKET, SO_RCVTIMEO,
                               &tiempo_espera, sizeof(tiempo_espera)) == -1) {
                    perror("setsockopt SO_RCVTIMEO al esperar cierre TCP");
                    goto cerrar;
                }
                fflush(stdout);
                do {
                    recibidos = recv(sckt_cliente, respuesta, sizeof(respuesta), 0);
                } while (recibidos == -1 && errno == EINTR);
                if (recibidos == -1) {
                    if (errno == EAGAIN || errno == EWOULDBLOCK) {
                        fprintf(stderr, "[TCP] Error: se agoto la espera de seguridad de %d segundos sin recibir el cierre del servidor.\n",
                                TIEMPO_ESPERA_CIERRE_TCP);
                    } else {
                        perror("recv al esperar cierre TCP");
                    }
                    goto cerrar;
                }
                if (recibidos > 0) {
                    fprintf(stderr, "[TCP] Datos inesperados al esperar el cierre del servidor.\n");
                    goto cerrar;
                }
                printf("[TCP] El servidor ha cerrado la conexion. Cierre por timeout de inactividad.\n");
            }
            putchar('\n');
            resultado = EXIT_SUCCESS;
            break;
        }
        if (strchr(orden, '\n') == NULL && !feof(fichero_ordenes)) {
            int caracter;
            // Descartar el resto de una orden que no cabe, sin enviarla por partes
            while ((caracter = fgetc(fichero_ordenes)) != '\n' && caracter != EOF) {
            }
            fprintf(stderr, "La orden no cabe en el buffer de entrada.\n");
            continue;
        }
        metodo = strtok(orden, " \t\r\n");
        recurso = strtok(NULL, " \t\r\n");
        indicador = strtok(NULL, " \t\r\n");
        if (metodo == NULL || recurso == NULL ||
            (indicador != NULL && strcmp(indicador, "k") != 0 && strcmp(indicador, "c") != 0)) {
            fprintf(stderr, "Uso: METODO /recurso [k|c]\n");
            continue;
        }
        cerrar_peticion = indicador != NULL && strcmp(indicador, "c") == 0;
        //Sin indicador no se especifica Connection y se mantiene el dialogo por defecto
        longitud = snprintf(peticion, sizeof(peticion),
                            "%s %s HTTP/1.1\r\n"
                            "Host: %s\r\n"
                            "%s\r\n", metodo, recurso, argv[1],
                            indicador == NULL ? "" :
                            (cerrar_peticion ? "Connection: close\r\n" : "Connection: keep-alive\r\n"));
        if (longitud < 0 || (size_t)longitud >= sizeof(peticion)) {
            fprintf(stderr, "La peticion HTTP no cabe en el buffer de %d bytes.\n", TAM_BUFFER);
            goto cerrar;
        }
        longitud_peticion = (size_t)longitud;

        if (tipo == SOCK_STREAM) {
            // Reconectar solo cuando ya hay una nueva peticion valida que enviar.
            if (sckt_cliente == -1) {
                sckt_cliente = establecer_conexion_tcp(&direccion, &direccion_local, argv[1]);
                if (sckt_cliente == -1) {
                    goto cerrar;
                }
                salida_abierta = 1;
            }
            // Completar los envios parciales, sin transmitir el '\0' de C
            while (total < longitud_peticion) {
                ssize_t n = send(sckt_cliente, peticion + total, longitud_peticion - total, MSG_NOSIGNAL);
                if (n == -1) {
                    if (errno == EINTR) {
                        continue;
                    }
                    if (errno == EPIPE || errno == ECONNRESET) {
                        fprintf(stderr, "[TCP] La conexion ha finalizado; no se puede enviar la peticion.\n");
                        goto cerrar;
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

        }

        total = 0;
        if (tipo == SOCK_STREAM) {
            // Reunir las cabeceras y conservar tambien el cuerpo que llegue con ellas
            while (longitud_cabeceras == 0) {
                ssize_t n;

                if (total == TAM_BUFFER) {
                    fprintf(stderr, "El buffer esta lleno antes de completar las cabeceras de respuesta.\n");
                    goto cerrar;
                }
                n = recv(sckt_cliente, respuesta + total, TAM_BUFFER - total, 0);
                if (n == -1) {
                    if (errno == EINTR) {
                        continue;
                    }
                    if (errno == ECONNRESET) {
                        fprintf(stderr, "[TCP] El servidor ha cerrado la conexion.\n");
                        goto cerrar;
                    }
                    perror("recv");
                    goto cerrar;
                }
                if (n == 0) {
                    if (total == 0) {
                        fprintf(stderr, "[TCP] El servidor ha cerrado la conexion.\n");
                    } else {
                        fprintf(stderr, "Respuesta incompleta: el servidor cerro antes de terminar las cabeceras.\n");
                    }
                    goto cerrar;
                }
                total += (size_t)n;
                respuesta[total] = '\0';
                longitud_cabeceras = validar_cabeceras(respuesta, total);
            }
        } else {
            ssize_t enviados, recibidos = -1;
            int intento, error_recepcion;

            // Cada peticion tiene hasta cinco intentos, usando el mismo socket y contenido
            for (intento = 1; intento <= MAX_INTENTOS_UDP; intento++) {
                // Enviar un unico datagrama, sin el '\0' de C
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
                alarma_expirada = 0;
                alarm(TIEMPO_ESPERA_UDP);
                // Esperar la respuesta; MSG_TRUNC permite detectar si no cabe
                do {
                    recibidos = recvfrom(sckt_cliente, respuesta, sizeof(respuesta) - 1, MSG_TRUNC, NULL, NULL);
                } while (recibidos == -1 && errno == EINTR && !alarma_expirada);
                error_recepcion = errno;
                alarm(0);
                if (recibidos != -1) {
                    break;
                }
                if (error_recepcion == EINTR && alarma_expirada) {
                    if (intento < MAX_INTENTOS_UDP) {
                        printf("[UDP] Timeout. Intento %d de %d.\n", intento + 1, MAX_INTENTOS_UDP);
                    }
                    continue;
                }
                errno = error_recepcion;
                perror("recvfrom");
                goto cerrar;
            }
            if (recibidos == -1) {
                fprintf(stderr, "[UDP] No se ha recibido respuesta tras %d intentos.\n", MAX_INTENTOS_UDP);
                goto cerrar;
            }
            if ((size_t)recibidos > TAM_BUFFER) {
                fprintf(stderr, "La respuesta UDP no cabe en el buffer de %d bytes.\n", TAM_BUFFER);
                goto cerrar;
            }
            total = (size_t)recibidos;
            respuesta[total] = '\0';
            longitud_cabeceras = validar_cabeceras(respuesta, total);
        }
        if (longitud_cabeceras <= 0) {
            if (longitud_cabeceras == 0) {
                fprintf(stderr, "El datagrama contiene cabeceras de respuesta incompletas.\n");
            }
            goto cerrar;
        }

        printf("[%s] Respuesta HTTP recibida:\n", argv[2]);
        if (!interpretar_respuesta(respuesta, (size_t)longitud_cabeceras, &longitud_contenido, &cerrar_respuesta)) {
            goto cerrar;
        }
        longitud_respuesta = (size_t)longitud_cabeceras + longitud_contenido;
        if (tipo == SOCK_STREAM) {
            // Pedir solo los bytes del cuerpo que todavia faltan, sin esperar al cierre
            while (total < longitud_respuesta) {
                ssize_t n = recv(sckt_cliente, respuesta + total, longitud_respuesta - total, 0);

                if (n == -1) {
                    if (errno == EINTR) {
                        continue;
                    }
                    if (errno == ECONNRESET) {
                        fprintf(stderr, "[TCP] El servidor ha cerrado la conexion.\n");
                        goto cerrar;
                    }
                    perror("recv");
                    goto cerrar;
                }
                if (n == 0) {
                    fprintf(stderr, "Respuesta incompleta: el servidor cerro antes de terminar el cuerpo.\n");
                    goto cerrar;
                }
                total += (size_t)n;
                respuesta[total] = '\0';
            }
        } else if (total != longitud_respuesta) {
            fprintf(stderr, "El cuerpo del datagrama no coincide con Content-Length.\n");
            goto cerrar;
        }
        printf("\nContenido HTML:\n");
        fwrite(respuesta + longitud_cabeceras, 1, longitud_contenido, stdout);
        putchar('\n');
        resultado = EXIT_SUCCESS;
        if (tipo == SOCK_STREAM && (cerrar_peticion || cerrar_respuesta)) {
            if (close(sckt_cliente) == -1) {
                sckt_cliente = -1;
                perror("close conexion TCP");
                resultado = EXIT_FAILURE;
                goto cerrar;
            }
            sckt_cliente = -1;
            printf("[TCP] Conexion finalizada.\n");
        }
    }
    printf("[%s] Dialogo finalizado.\n", argv[2]);

cerrar:
    if (tipo == SOCK_DGRAM) {
        alarm(0);
    }
    if (sckt_cliente != -1 && close(sckt_cliente) == -1) {
        perror("close");
        resultado = EXIT_FAILURE;
    }
    if (fichero_ordenes != NULL && fclose(fichero_ordenes) == EOF) {
        perror("fclose fichero de ordenes");
        resultado = EXIT_FAILURE;
    }
    if (salida_abierta) {
        // fclose vacia los buffers antes de cerrar las dos salidas al mismo fichero
        if (fclose(stdout) == EOF) {
            perror("fclose salida");
            resultado = EXIT_FAILURE;
        }
        if (fclose(stderr) == EOF) {
            resultado = EXIT_FAILURE;
        }
    }
    return resultado;
}
