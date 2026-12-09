/*
** Fichero: servidor.c
** Autor:
** Mario Herrero García DNI 70910938Y
*/

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#define PUERTO 10938
#define TIEMPO_ESPERA_TCP 5
#define TIEMPO_ESPERA_SELECT 1 //Evita que el servidor quede bloqueado si recibe SIGTERM
#define MAX_LINEA 516 // Incluye los dos bytes de CR-LF
#define TAM_BUFFER 8192 // Capacidad local, no limite del protocolo. Se reserva otro byte para '\0'

static volatile sig_atomic_t finalizar_servidor = 0;

// El manejador solo solicita el cierre; los recursos se liberan fuera de el
static void solicitar_finalizacion(int senal)
{
    (void)senal;
    finalizar_servidor = 1;
}

// Devuelve los bytes hasta CR-LF CR-LF, 0 si faltan datos y -1 si hay error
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
                return 0; // El LF puede llegar en el siguiente recv
            }
            //Si el siguiente caracter no es salto de linea, la delimitacion es incorrecta
            if (peticion[i + 1] != '\n') {
                goto delimitacion_incorrecta;
            }
            //Solo se cumple si el inicio de linea es un retorno de carro y no es la primera linea
            if (i == inicio_linea && inicio_linea > 0) {
                return (int)(i + 2); // Los bytes posteriores no pertenecen a estas cabeceras
            }
            i++;
            inicio_linea = i + 1;
        //NO ES RETORNO DE CARRO
        } else {
            //Si no es retorno de carro y es salto de linea, MAL
            if (peticion[i] == '\n') {
                goto delimitacion_incorrecta;
            }
            // Reservar dos bytes para el CR-LF, aunque todavia no haya llegado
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

// Interpretacion comun para TCP y UDP
static int interpretar_peticion(const char *peticion, size_t longitud, const char *protocolo,
                               char *metodo_solicitado, char *recurso_solicitado, int *cerrar_conexion)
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
    //Sustituimos el \r por \0
    *fin_linea = '\0';
    // Separar los tres campos de la primera linea, sin validar todo el estandar HTTP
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
        // Quitar solo los espacios y tabuladores que rodean el valor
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
        // Las demas cabeceras se permiten sin utilizarlas todavia
        linea = fin_linea + 2;
    }
    // Los campos caben en MAX_LINEA tras validar la longitud de la primera linea
    strcpy(metodo_solicitado, metodo);
    strcpy(recurso_solicitado, recurso);
    // Sin Connection: close, el dialogo puede continuar por defecto
    *cerrar_conexion = conexion != NULL && strcasecmp(conexion, "close") == 0;
    /* printf("Protocolo: %s\nMetodo: %s\nRecurso: %s\nVersion HTTP: %s\n"
           "Host: %s\nConnection: %s\n", protocolo, metodo, recurso, version, 
           host != NULL ? host : "(no indicado)", conexion != NULL ? conexion : "(no indicada)"); //PRINTF INUTIL DEPUES DE DEMONIZAR*/
    return 1;

incorrecta:
    fprintf(stderr, "Peticion HTTP incorrecta: linea inicial o cabeceras no validas.\n");
    return 0;
}

// Compartir el registro entre TCP y UDP, abriendo el fichero solo para cada linea
static void registrar_peticion(const struct sockaddr_in *cliente, const char *protocolo,
                               const char *recurso, const char *resultado_peticion)
{
    char direccion_ip[INET_ADDRSTRLEN], nombre_host[NI_MAXHOST], fecha[32], linea[TAM_BUFFER];
    time_t ahora = time(NULL);
    struct tm *hora_local;
    int descriptor_log, longitud;
    ssize_t escritos;

    if (inet_ntop(AF_INET, &cliente->sin_addr, direccion_ip, sizeof(direccion_ip)) == NULL) {
        perror("inet_ntop");
        return;
    }
    if (getnameinfo((const struct sockaddr *)cliente, sizeof(*cliente),
                    nombre_host, sizeof(nombre_host), NULL, 0, 0) != 0) {
        strcpy(nombre_host, direccion_ip);
    }
    hora_local = ahora == (time_t)-1 ? NULL : localtime(&ahora);
    if (hora_local == NULL || strftime(fecha, sizeof(fecha), "%d/%m/%Y %H:%M:%S", hora_local) == 0) {
        fprintf(stderr, "No se pudo obtener la fecha para peticiones.log.\n");
        return;
    }
    longitud = snprintf(linea, sizeof(linea), "%s | %s | %s | %s | %u | %s | %s\n",
                        fecha, nombre_host, direccion_ip, protocolo,
                        (unsigned)ntohs(cliente->sin_port), recurso, resultado_peticion);
    if (longitud < 0 || (size_t)longitud >= sizeof(linea)) {
        fprintf(stderr, "La linea de peticiones.log no cabe en el buffer.\n");
        return;
    }
    descriptor_log = open("peticiones.log", O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (descriptor_log == -1) {
        perror("peticiones.log");
        return;
    }
    // O_APPEND y un unico write evitan mezclar las lineas de distintos procesos en Linux
    do {
        escritos = write(descriptor_log, linea, (size_t)longitud);
    } while (escritos == -1 && errno == EINTR);
    if (escritos == -1) {
        perror("write peticiones.log");
    } else if (escritos != longitud) {
        fprintf(stderr, "Escritura incompleta en peticiones.log.\n");
    }
    if (close(descriptor_log) == -1) {
        perror("close peticiones.log");
    }
}

// Construye las respuestas 200, 404 y 501 mediante la misma logica para TCP y UDP
static int construir_respuesta(const char *metodo, const char *recurso, char *respuesta,
                              int *cerrar_conexion, int tipo, const char **resultado_peticion)
{
    char ruta[MAX_LINEA + 4], contenido[TAM_BUFFER];
    char cabecera_keep_alive[64] = "";
    const char *estado = "200 OK";
    FILE *archivo = NULL;
    size_t longitud_contenido;
    int longitud_ruta, longitud_cabeceras, error_lectura;

    // CONTROL DEL METODO Y DEL RECURSO (El archivo solicitado)
    if (strcmp(metodo, "GET") != 0) {
        // Resolver el metodo antes de intentar abrir el recurso
        estado = "501 Not Implemented";
        *cerrar_conexion = 1;
        strcpy(contenido, "<html><body><h1>501 Not Implemented</h1></body></html>");
        longitud_contenido = strlen(contenido);
    } else {
        // Admitir /nombre sin subdirectorios ni los nombres especiales "." y ".."
        if (recurso[0] == '/' && recurso[1] != '\0' &&
            strchr(recurso + 1, '/') == NULL && strchr(recurso + 1, '\\') == NULL &&
            strcmp(recurso + 1, ".") != 0 && strcmp(recurso + 1, "..") != 0) {
            //Se especifica la ruta del archivo a abrir
            longitud_ruta = snprintf(ruta, sizeof(ruta), "www%s", recurso);
            if (longitud_ruta < 0 || (size_t)longitud_ruta >= sizeof(ruta)) {
                *resultado_peticion = "Error: la ruta del recurso no cabe en el buffer";
                fprintf(stderr, "La ruta del recurso no cabe en el buffer.\n");
                return -1;
            }
            archivo = fopen(ruta, "rb");
            if (archivo == NULL && errno != ENOENT) {
                *resultado_peticion = "Error al abrir el archivo";
                perror(ruta);
                return -1;
            }
        }
        if (archivo == NULL) {
            // El mismo 404 sirve para recursos no permitidos y archivos ausentes
            estado = "404 Not Found";
            strcpy(contenido, "<html><body><h1>404 Not Found</h1></body></html>");
            longitud_contenido = strlen(contenido);
        } else {
            longitud_contenido = fread(contenido, 1, sizeof(contenido), archivo);
            error_lectura = ferror(archivo);
            if (fclose(archivo) == EOF) {
                *resultado_peticion = "Error al cerrar el archivo";
                perror("fclose");
                return -1;
            }
            if (error_lectura) {
                *resultado_peticion = "Error al leer el archivo";
                fprintf(stderr, "Error al leer el archivo %s.\n", ruta);
                return -1;
            }
        }
    }

    // El timeout de inactividad se aplica unicamente a las conexiones TCP
    if (tipo == SOCK_STREAM && !*cerrar_conexion) {
        snprintf(cabecera_keep_alive, sizeof(cabecera_keep_alive),
                 "Keep-Alive: timeout=%d\r\n", TIEMPO_ESPERA_TCP);
    }
    // Content-Length cuenta los bytes del cuerpo, tanto del archivo como del error
    longitud_cabeceras = snprintf(respuesta, TAM_BUFFER + 1,
                                 "HTTP/1.1 %s\r\n"
                                 "Server: Servidor de Mario\r\n"
                                 "Connection: %s\r\n"
                                 "%s"
                                 "Content-Length: %zu\r\n\r\n", estado,
                                 *cerrar_conexion ? "close" : "keep-alive",
                                 cabecera_keep_alive, longitud_contenido);
    if (longitud_cabeceras < 0 || (size_t)longitud_cabeceras + longitud_contenido > TAM_BUFFER) {
        *resultado_peticion = "Error: la respuesta HTTP no cabe en el buffer";
        fprintf(stderr, "La respuesta HTTP no cabe en el buffer de %d bytes.\n", TAM_BUFFER);
        return -1;
    }
    memcpy(respuesta + longitud_cabeceras, contenido, longitud_contenido);
    respuesta[longitud_cabeceras + longitud_contenido] = '\0';
    *resultado_peticion = estado;
    /* printf("Respuesta HTTP generada: %s\n", estado); */
    return longitud_cabeceras + (int)longitud_contenido;
}

static void atender_tcp(int sckt_tcp_conexion, const struct sockaddr_in *cliente)
{
    struct timeval tiempo_espera = {TIEMPO_ESPERA_TCP, 0};

    // Cada recv puede esperar hasta cinco segundos sin recibir nuevos datos
    if (setsockopt(sckt_tcp_conexion, SOL_SOCKET, SO_RCVTIMEO,
                   &tiempo_espera, sizeof(tiempo_espera)) == -1) {
        perror("setsockopt SO_RCVTIMEO");
        return;
    }
    while (1) {
        char buffer_http[TAM_BUFFER + 1], metodo[MAX_LINEA], recurso[MAX_LINEA];
        size_t total = 0, enviados = 0;
        int longitud_cabeceras = 0, longitud_respuesta, cerrar_conexion;
        const char *resultado_peticion;

        // Acumular hasta CR-LF CR-LF, incluso si el delimitador llega dividido
        //El bucle termina al recibir el final de las cabeceras
        while (longitud_cabeceras == 0) {
            ssize_t n;

            if (total == TAM_BUFFER) {
                fprintf(stderr, "[TCP] El buffer esta lleno antes de completar las cabeceras.\n");
                return;
            }
            n = recv(sckt_tcp_conexion, buffer_http + total, TAM_BUFFER - total, 0);
            if (n == -1) {
                if (errno == EINTR) {
                    continue;
                }
                if (errno == EAGAIN || errno == EWOULDBLOCK) {
                    /* printf("[TCP] Timeout de %d segundos. Finalizando conexion.\n", TIEMPO_ESPERA_TCP);  //PRINTF INUTIL DEPUES DE DEMONIZAR */
                    return;
                }
                perror("recv TCP");
                return;
            }
            if (n == 0) {
                if (total != 0) {
                    fprintf(stderr, "[TCP] El cliente cerro la conexion antes de completar las cabeceras.\n");
                }
                return;
            }
            total += (size_t)n;
            buffer_http[total] = '\0';
            longitud_cabeceras = validar_cabeceras(buffer_http, total);
        }
        if (longitud_cabeceras == -1) {
            return;
        }
        // El dialogo es secuencial: interpretar una peticion cada vez
        total = (size_t)longitud_cabeceras;
        buffer_http[total] = '\0';
        if (!interpretar_peticion(buffer_http, total, "TCP", metodo, recurso, &cerrar_conexion)) {
            return;
        }
        /* printf("[TCP] Peticion recibida:\n%s", buffer_http); //PRINTF INUTIL DESPUES DE DAEMONIZAR */

        // Reutilizar el buffer de la peticion para almacenar la respuesta
        longitud_respuesta = construir_respuesta(metodo, recurso, buffer_http, &cerrar_conexion,
                                                SOCK_STREAM, &resultado_peticion);
        if (longitud_respuesta == -1) {
            registrar_peticion(cliente, "TCP", recurso, resultado_peticion);
            return;
        }
        // Enviar las cabeceras y el HTML, completando los envios parciales
        while (enviados < (size_t)longitud_respuesta) {
            ssize_t n = send(sckt_tcp_conexion, buffer_http + enviados,
                             (size_t)longitud_respuesta - enviados, MSG_NOSIGNAL);
            if (n == -1) {
                if (errno == EINTR) {
                    continue;
                }
                perror("send TCP");
                registrar_peticion(cliente, "TCP", recurso, "Error al enviar la respuesta TCP");
                return;
            }
            if (n == 0) {
                fprintf(stderr, "[TCP] send no pudo avanzar.\n");
                registrar_peticion(cliente, "TCP", recurso, "Error: envio TCP sin progreso");
                return;
            }
            enviados += (size_t)n;
        }
        /* printf("[TCP] Respuesta HTTP enviada (%d bytes).\n", longitud_respuesta); //PRINTF INUTIL DESPUES DE DAEMONIZAR */
        registrar_peticion(cliente, "TCP", recurso, resultado_peticion);
        if (cerrar_conexion) {
            return;
        }
        /* printf("[TCP] Conexion abierta; esperando otra peticion.\n"); //PRINTF INUTIL DESPUES DE DAEMONIZAR */
    }
}

static void atender_udp(int sckt_udp)
{
    struct sockaddr_in cliente = {0};
    socklen_t longitud_cliente = sizeof(cliente);
    char buffer_http[TAM_BUFFER + 1], metodo[MAX_LINEA], recurso[MAX_LINEA];
    ssize_t recibidos, enviados;
    int longitud_cabeceras, longitud_respuesta, cerrar_conexion;
    const char *resultado_peticion;

    // Recibir un datagrama y obtener la direccion y puerto del cliente.
    // MSG_TRUNC permite detectar si el datagrama no cabe en el buffer
    recibidos = recvfrom(sckt_udp, buffer_http, sizeof(buffer_http) - 1, MSG_TRUNC,
                         (struct sockaddr *)&cliente, &longitud_cliente);
    if (recibidos == -1) {
        perror("recvfrom UDP");
        return;
    }
    if ((size_t)recibidos > TAM_BUFFER) {
        fprintf(stderr, "[UDP] El datagrama no cabe en el buffer de %d bytes.\n", TAM_BUFFER);
        return;
    }
    buffer_http[recibidos] = '\0';
    longitud_cabeceras = validar_cabeceras(buffer_http, (size_t)recibidos);
    if (longitud_cabeceras == 0) {
        fprintf(stderr, "[UDP] El datagrama contiene una peticion incompleta.\n");
        return;
    }
    if (longitud_cabeceras == -1 ||
        !interpretar_peticion(buffer_http, (size_t)longitud_cabeceras, "UDP", metodo, recurso, &cerrar_conexion)) {
        return;
    }
    /* printf("[UDP] Peticion recibida:\n%s", buffer_http); //PRINTF INUTIL DESPUES DE DAEMONIZAR */

    // Connection controla el dialogo del cliente, sin cerrar el socket UDP del servidor
    longitud_respuesta = construir_respuesta(metodo, recurso, buffer_http, &cerrar_conexion,
                                            SOCK_DGRAM, &resultado_peticion);
    if (longitud_respuesta == -1) {
        registrar_peticion(&cliente, "UDP", recurso, resultado_peticion);
        return;
    }
    // Enviar las cabeceras y el HTML juntos, en un unico datagrama
    enviados = sendto(sckt_udp, buffer_http, (size_t)longitud_respuesta, 0,
                      (const struct sockaddr *)&cliente, longitud_cliente);
    if (enviados == -1) {
        perror("sendto UDP");
        registrar_peticion(&cliente, "UDP", recurso, "Error al enviar la respuesta UDP");
        return;
    }
    if (enviados != longitud_respuesta) {
        fprintf(stderr, "[UDP] Envio incompleto del datagrama.\n");
        registrar_peticion(&cliente, "UDP", recurso, "Error: envio incompleto del datagrama");
        return;
    }
    /* printf("[UDP] Respuesta HTTP enviada (%d bytes).\n", longitud_respuesta); //PRINTF INUTIL DESPUES DE DAEMONIZAR */
    registrar_peticion(&cliente, "UDP", recurso, resultado_peticion);
}

int main(void)
{
    int sckt_tcp_escucha = -1, sckt_udp = -1;
    struct sockaddr_in direccion = {0};
    struct sigaction accion_hijos = {0};
    struct sigaction accion_finalizacion = {0};
    fd_set descriptores_lectura;
    int sckt_mayor;
    int descriptor_nulo = -1, descriptor_log;
    int es_demonio = 0, resultado = EXIT_FAILURE;
    int reutilizar_direccion = 1;
    pid_t pid_demonio;

    // Como en el ejemplo, evitar zombies sin esperar a cada hijo
    accion_hijos.sa_handler = SIG_IGN;
    sigemptyset(&accion_hijos.sa_mask);
    if (sigaction(SIGCHLD, &accion_hijos, NULL) == -1) {
        perror("sigaction SIGCHLD");
        goto cerrar;
    }
    accion_finalizacion.sa_handler = solicitar_finalizacion;
    sigemptyset(&accion_finalizacion.sa_mask);
    accion_finalizacion.sa_flags = 0; // Permitir que SIGTERM interrumpa select
    if (sigaction(SIGTERM, &accion_finalizacion, NULL) == -1) {
        perror("sigaction SIGTERM");
        goto cerrar;
    }

    // Crear los sockets TCP y UDP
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
    // Permitir reiniciar TCP aunque queden conexiones anteriores en TIME_WAIT
    if (setsockopt(sckt_tcp_escucha, SOL_SOCKET, SO_REUSEADDR,
                   &reutilizar_direccion, sizeof(reutilizar_direccion)) == -1) {
        perror("setsockopt SO_REUSEADDR");
        goto cerrar;
    }

    // Ambos protocolos utilizan la misma direccion y numero de puerto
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

    // Comprobar estas aperturas mientras los errores aun se ven en la terminal
    descriptor_log = open("peticiones.log", O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (descriptor_log == -1) {
        perror("peticiones.log");
        goto cerrar;
    }
    if (close(descriptor_log) == -1) {
        perror("close peticiones.log");
        goto cerrar;
    }
    descriptor_nulo = open("/dev/null", O_RDWR);
    if (descriptor_nulo == -1) {
        perror("/dev/null");
        goto cerrar;
    }
    if (finalizar_servidor) {
        resultado = EXIT_SUCCESS;
        goto cerrar;
    }
    printf("Servidor TCP y UDP en 0.0.0.0:%d\n", PUERTO);
    fflush(NULL);
    // Los sockets ya estan preparados cuando el proceso inicial devuelve el control
    pid_demonio = fork();
    if (pid_demonio == -1) {
        perror("fork demonio");
        goto cerrar;
    }
    if (pid_demonio > 0) {
        printf("Servidor demonio iniciado. PID: %ld\n", (long)pid_demonio);
        resultado = EXIT_SUCCESS;
        goto cerrar;
    }
    // Crear una sesion y un grupo propios, conservando el directorio de trabajo
    if (setsid() == -1) {
        perror("setsid");
        goto cerrar;
    }
    es_demonio = 1;
    if (dup2(descriptor_nulo, STDIN_FILENO) == -1 ||
        dup2(descriptor_nulo, STDOUT_FILENO) == -1 ||
        dup2(descriptor_nulo, STDERR_FILENO) == -1) {
        perror("dup2 /dev/null");
        goto cerrar;
    }
    if (close(descriptor_nulo) == -1) {
        descriptor_nulo = -1;
        perror("close /dev/null");
        goto cerrar;
    }
    descriptor_nulo = -1;

    //Obtenemos el descriptor de socket mayor para select
    if (sckt_tcp_escucha > sckt_udp) {
        sckt_mayor = sckt_tcp_escucha;
    } else {
        sckt_mayor = sckt_udp;
    }

    while (!finalizar_servidor) {
        // Una espera acotada evita bloquear el cierre si SIGTERM llega justo antes de select
        struct timeval espera_select = {TIEMPO_ESPERA_SELECT, 0};

        // select modifica el conjunto: reconstruirlo antes de cada espera
        FD_ZERO(&descriptores_lectura); //Vacia el conjunto de descriptores
        FD_SET(sckt_tcp_escucha, &descriptores_lectura); //Añade el socket TCP al conjunto
        FD_SET(sckt_udp, &descriptores_lectura); //Añade el socket UDP al conjunto
        if (select(sckt_mayor + 1, &descriptores_lectura, NULL, NULL, &espera_select) == -1) { //Espera actividad o la expiracion de la espera
            if (errno == EINTR) {
                continue;
            }
            perror("select");
            goto cerrar;
        }
        if (finalizar_servidor) {
            break;
        }

        if (FD_ISSET(sckt_tcp_escucha, &descriptores_lectura)) {
            int sckt_tcp_conexion;
            pid_t pid_hijo;
            struct sockaddr_in cliente = {0};
            socklen_t longitud_cliente;

            do {
                longitud_cliente = sizeof(cliente);
                sckt_tcp_conexion = accept(sckt_tcp_escucha, (struct sockaddr *)&cliente, &longitud_cliente);
            } while (sckt_tcp_conexion == -1 && errno == EINTR && !finalizar_servidor);
            if (sckt_tcp_conexion == -1) {
                if (!finalizar_servidor) {
                    perror("accept TCP");
                }
            } else {
                if (!finalizar_servidor) {
                    /* printf("[TCP] Cliente conectado.\n"); //PRINTF INUTIL DESPUES DE DEMONIZAR */
                    // Vaciar la salida antes de heredar sus buffers mediante fork
                    fflush(NULL);
                    pid_hijo = fork();
                    if (pid_hijo == -1) {
                        perror("fork TCP");
                    } else if (pid_hijo == 0) {
                        // El hijo solo necesita el socket de esta conexion TCP
                        if (close(sckt_tcp_escucha) == -1) {
                            perror("close escucha TCP en hijo");
                        }
                        if (close(sckt_udp) == -1) {
                            perror("close UDP en hijo");
                        }
                        // El hijo termina con SIGTERM; no ejecuta el bucle principal del demonio
                        accion_finalizacion.sa_handler = SIG_DFL;
                        if (sigaction(SIGTERM, &accion_finalizacion, NULL) == -1) {
                            perror("sigaction SIGTERM en hijo");
                        } else if (!finalizar_servidor) {
                            atender_tcp(sckt_tcp_conexion, &cliente);
                        }
                        if (close(sckt_tcp_conexion) == -1) {
                            perror("close conexion TCP");
                        }
                        /* printf("[TCP] Conexion finalizada. PID: %ld\n", (long)getpid()); //PRINTF INUTIL DESPUES DE DAEMONIZAR */
                        exit(EXIT_SUCCESS);
                    } /*else {
                        // El padre vuelve a select mientras el hijo atiende el dialogo
                        printf("[TCP] Proceso hijo creado. PID: %ld\n", (long)pid_hijo); //PRINTF INUTIL DESPUES DE DAEMONIZAR
                    }*/
                }
                // Cerrar solo la conexion; el socket de escucha sigue abierto
                if (close(sckt_tcp_conexion) == -1) {
                    perror("close conexion TCP");
                }
            }
        }

        // Comprobacion independiente: ambos sockets pueden tener actividad
        if (!finalizar_servidor && FD_ISSET(sckt_udp, &descriptores_lectura)) {
            atender_udp(sckt_udp);
        }
    }
    resultado = EXIT_SUCCESS;

cerrar:
    if (sckt_udp != -1 && close(sckt_udp) == -1) {
        perror("close UDP");
        resultado = EXIT_FAILURE;
    }
    if (sckt_tcp_escucha != -1 && close(sckt_tcp_escucha) == -1) {
        perror("close escucha TCP");
        resultado = EXIT_FAILURE;
    }
    if (descriptor_nulo != -1 && close(descriptor_nulo) == -1) {
        perror("close /dev/null");
        resultado = EXIT_FAILURE;
    }
    // setsid aislo este grupo: SIGTERM solo alcanza al demonio y a sus hijos TCP
    if (es_demonio && kill(0, SIGTERM) == -1) {
        perror("kill grupo del servidor");
        resultado = EXIT_FAILURE;
    }
    return resultado;
}
