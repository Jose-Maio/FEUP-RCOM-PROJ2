#define _POSIX_C_SOURCE 200809L

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <netdb.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#define SIZE 1024

/* Guarda as partes da URL necessárias para o download. */
typedef struct {
    char host[SIZE], user[SIZE], password[SIZE], path[SIZE];
    char *filename;
    int port;
} Url;

/* Termina com uma mensagem se uma etapa falhar. */
static void check(int success, const char *phase)
{
    if (!success) {
        fprintf(stderr, "Erro: %s.\n", phase);
        exit(EXIT_FAILURE);
    }
}

/* Converte códigos da URL, como %20 para espaço. */
static int decode(char *text)
{
    char *out = text; // Lê e reescreve o texto no mesmo array.
    while (*text) {
        unsigned char c = (unsigned char)*text++;
        if (c == '%') {
            // Depois de '%' têm de existir dois dígitos hexadecimais.
            if (!text[0] || !text[1] || !isxdigit((unsigned char)text[0]) ||
                !isxdigit((unsigned char)text[1]))
                return -1;
            char hex[] = {text[0], text[1], '\0'};
            c = (unsigned char)strtol(hex, NULL, 16);
            text += 2; // Salta os dois dígitos já convertidos.
        }
        // Impede caracteres de controlo, como CR/LF, nos comandos FTP.
        if (c < 32 || c == 127)
            return -1;
        *out++ = (char)c;
    }
    *out = '\0';
    return 0;
}

/* Separa ftp://[user:password@]host[:port]/path. */
static int parse_url(const char *text, Url *url)
{
    if (strncmp(text, "ftp://", 6) != 0 || strlen(text) >= SIZE)
        return -1;
    char copy[SIZE];
    strcpy(copy, text + 6); // Ignora o prefixo "ftp://".
    char *path = strchr(copy, '/');
    if (!path || !path[1])
        return -1;
    strcpy(url->path, path);
    *path = '\0'; // Separa o servidor do caminho na cópia da URL.

    strcpy(url->user, "anonymous");
    strcpy(url->password, "anonymous@");
    char *host = copy;
    char *at = strrchr(copy, '@');
    if (at) {
        *at = '\0';
        char *password = strchr(copy, ':');
        if (!password)
            return -1;
        *password++ = '\0'; // Termina o utilizador e avança para a password.
        strcpy(url->user, copy);
        strcpy(url->password, password);
        host = at + 1;
    }

    url->port = 21; // Usa a porta FTP habitual, salvo se a URL indicar outra.
    char *port = strchr(host, ':');
    if (port) {
        *port++ = '\0';
        if (!*port || strspn(port, "0123456789") != strlen(port))
            return -1;
        char *end;
        errno = 0;
        long value = strtol(port, &end, 10);
        if (errno || *end || value < 1 || value > 65535)
            return -1;
        url->port = (int)value;
    }

    if (!*host || strspn(host, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-") != strlen(host))
        return -1;
    strcpy(url->host, host);

    // Converte códigos como %20 antes de usar estes campos.
    if (decode(url->user) < 0 || decode(url->password) < 0 ||
        decode(url->path) < 0 || !url->user[0])
        return -1;
    url->filename = strrchr(url->path, '/') + 1; // Nome local: tudo após a última barra.

    if (!*url->filename || !strcmp(url->filename, ".") || !strcmp(url->filename, "..") ||
        strpbrk(url->filename, "\\:"))
        return -1;
    return 0;
}

/* Abre uma ligação TCP para o IP e porta indicados. */
static int connect_tcp(struct in_addr ip, int port)
{
    int connection = socket(AF_INET, SOCK_STREAM, 0);
    if (connection < 0)
        return -1;
    struct sockaddr_in address = {0};
    address.sin_family = AF_INET;
    address.sin_addr = ip;
    address.sin_port = htons((unsigned short)port); // A rede usa ordem de bytes big endian.
    struct timeval timeout = {30, 0}; // Timeout de envio e receção: 30 segundos.

    if (setsockopt(connection, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) < 0 ||
        setsockopt(connection, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) < 0 ||
        connect(connection, (struct sockaddr *)&address, sizeof(address)) < 0) {
        close(connection);
        return -1;
    }
    return connection;
}

/* Lê respostas FTP, incluindo várias linhas: 220-... até 220 ... */
static int read_reply(FILE *control, char *reply)
{
    // Uma linha FTP pode chegar dividida por vários segmentos TCP.
    if (!fgets(reply, SIZE, control) || !strchr(reply, '\n'))
        return -1;
    printf("< %s", reply);
    int code = atoi(reply);
    if (code < 100 || code > 599 || strlen(reply) < 4)
        return -1;
    if (reply[3] != '-') // O hífen após o código anuncia várias linhas.
        return reply[3] == ' ' || reply[3] == '\r' ? code : -1;

    char prefix[4];
    memcpy(prefix, reply, 3); // Guarda o código que deve aparecer na última linha.
    prefix[3] = '\0';
    do {
        if (!fgets(reply, SIZE, control) || !strchr(reply, '\n'))
            return -1;
        printf("< %s", reply);
    // Só termina quando reaparecer o código inicial com espaço ou CR.
    } while (strncmp(reply, prefix, 3) || (reply[3] != ' ' && reply[3] != '\r'));
    return code;
}

/* Envia um comando FTP e devolve o código da resposta. */
static int command(FILE *control, const char *name, const char *argument, char *reply)
{
    char text[SIZE + 16];
    // Junta comando e argumento opcional, terminando com CRLF.
    int length = snprintf(text, sizeof(text), "%s%s%s\r\n",
                          name, argument ? " " : "", argument ? argument : "");
    printf("> %s\n", name);
    // send pode aceitar apenas parte dos bytes.
    for (int sent = 0; sent < length;) {
        int n = (int)send(fileno(control), text + sent, (size_t)(length - sent), 0);
        if (n < 0 && errno == EINTR) // Um sinal interrompeu o envio; podemos repetir.
            continue;
        if (n <= 0)
            return -1;
        sent += n;
    }
    return read_reply(control, reply);
}

/* Autentica com USER e, se necessário, PASS. */
static int login(FILE *control, const Url *url)
{
    char reply[SIZE];
    int code = command(control, "USER", url->user, reply);
    if (code == 331)
        code = command(control, "PASS", url->password, reply);
    return code == 230;
}

/* Obtém a porta PASV e abre a ligação de dados. */
static int open_data(FILE *control, struct in_addr ip)
{
    char reply[SIZE], end;
    unsigned int h1, h2, h3, h4, p1, p2;
    if (command(control, "PASV", NULL, reply) != 227)
        return -1;
    char *tuple = strchr(reply, '(');
    // Lê os seis números de PASV e o ')' final; cada número deve caber num byte.
    if (!tuple || sscanf(tuple, "(%u,%u,%u,%u,%u,%u%c",
                         &h1, &h2, &h3, &h4, &p1, &p2, &end) != 7 ||
        end != ')' || h1 > 255 || h2 > 255 || h3 > 255 || h4 > 255 ||
        p1 > 255 || p2 > 255 || p1 * 256 + p2 == 0)
        return -1;

    // Usa o IP do controlo para evitar IPs privados anunciados atrás de NAT.
    return connect_tcp(ip, (int)(p1 * 256 + p2)); // Os dois últimos números formam a porta.
}

/* Recebe o ficheiro e verifica a confirmação final do servidor. */
static int download_file(FILE *control, int data, const Url *url)
{
    FILE *file = fopen(url->filename, "wbx"); // Não substitui ficheiros existentes.
    if (!file) {
        perror(url->filename);
        return 0;
    }
    char reply[SIZE], buffer[65536];
    const char *error = "pedido RETR";
    int code = command(control, "RETR", url->path, reply);
    if (code != 125 && code != 150) // Respostas preliminares: o servidor vai enviar dados.
        goto finish;

    error = "transferencia de dados";
    int n;
    // Guarda por blocos, sem carregar o ficheiro inteiro na memória.
    while ((n = (int)recv(data, buffer, sizeof(buffer), 0)) > 0) {
        if (fwrite(buffer, 1, (size_t)n, file) != (size_t)n)
            goto finish;
    }
    if (n < 0) // Negativo indica erro; zero indica fim do fluxo de dados.
        goto finish;
    shutdown(data, SHUT_WR); // Envia FIN nos dados antes de esperar pela confirmação FTP.
    error = "confirmacao da transferencia";
    code = read_reply(control, reply); // O sucesso final chega pela ligação de controlo.
    if (code == 226 || code == 250)
        error = NULL;

finish: // Tanto o sucesso como as falhas passam por este fecho.
    if (fclose(file) != 0)
        error = "gravacao do ficheiro";
    if (error) {
        fprintf(stderr, "Erro: %s.\n", error);
        remove(url->filename); // Remove o ficheiro incompleto criado nesta tentativa.
    }
    return error == NULL;
}

/* Coordena as etapas do download. */
int main(int argc, char **argv)
{
    Url url;

    check(argc == 2 && parse_url(argv[1], &url) == 0,
          "Uso: ./download ftp://[user:password@]host[:port]/path");
    signal(SIGPIPE, SIG_IGN); // Evita terminar por sinal se a ligação for fechada.

    /* 1. Resolver o nome e ligar ao servidor. */
    struct hostent *host = gethostbyname(url.host);
    check(host != NULL, "resolucao DNS");
    struct in_addr ip;
    memcpy(&ip, host->h_addr_list[0], sizeof(ip));
    int connection = connect_tcp(ip, url.port);
    check(connection >= 0, "ligacao de controlo");
    FILE *control = fdopen(connection, "r");
    check(control != NULL, "abertura do controlo");

    /* 2. Receber a saudacao e autenticar. */
    char reply[SIZE];
    int code = read_reply(control, reply);
    if (code == 120)
        code = read_reply(control, reply);
    check(code == 220, "saudacao do servidor");
    check(login(control, &url), "autenticacao");

    /* 3. Selecionar modo binario e abrir a ligacao de dados. */
    check(command(control, "TYPE", "I", reply) == 200, "modo binario");
    int data = open_data(control, ip);
    check(data >= 0, "modo passivo / ligacao de dados");

    /* 4. Descarregar e terminar. */
    check(download_file(control, data, &url), "download do ficheiro");
    close(data);
    if (command(control, "QUIT", NULL, reply) != 221)
        fprintf(stderr, "Aviso: o servidor nao confirmou QUIT.\n");
    fclose(control);
    printf("Download concluido: %s\n", url.filename);
    return EXIT_SUCCESS;
}
