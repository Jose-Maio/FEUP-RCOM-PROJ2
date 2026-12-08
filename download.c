#define _POSIX_C_SOURCE 200809L // Disponibiliza funções POSIX, como fdopen.

#include <arpa/inet.h>  // Endereços IPv4 e conversão de portas.
#include <ctype.h>      // Verificação de caracteres hexadecimais.
#include <errno.h>      // Códigos de erro, como EINTR.
#include <netdb.h>      // Resolução de nomes com gethostbyname.
#include <signal.h>     // Tratamento de sinais, como SIGPIPE.
#include <stdio.h>      // Leitura, escrita e ficheiros.
#include <stdlib.h>     // Conversão de números e saída do programa.
#include <string.h>     // Operações sobre strings e memória.
#include <sys/socket.h> // Criação e utilização de sockets.
#include <sys/time.h>   // Estrutura usada nos timeouts.
#include <unistd.h>     // Fecho de sockets com close.

#define SIZE 1024 // Tamanho dos arrays de texto, em bytes.

/* Guarda as partes da URL necessárias para o download. */
typedef struct {
    char host[SIZE], user[SIZE], password[SIZE], path[SIZE]; // Servidor, credenciais e caminho.
    char *filename; // Aponta para o nome do ficheiro dentro de path.
    int port;      // Porta TCP da ligação de controlo.
} Url;

/* Verifica uma condição; se for falsa, mostra a fase e termina. */
static void check(int success, const char *phase)
{
    if (!success) { // Zero significa que a operação falhou.
        fprintf(stderr, "Erro: %s.\n", phase); // Mostra a fase que falhou.
        exit(EXIT_FAILURE); // Termina o programa com código de erro.
    }
}

/* Converte %XX no próprio texto: %20 passa a espaço. Devolve 0 ou -1. */
static int decode(char *text)
{
    char *out = text; // Posição onde vamos escrever o próximo caráter.
    while (*text) { // Continua até ao fim da string, marcado por '\0'.
        unsigned char c = (unsigned char)*text++; // Lê um caráter e avança a entrada.
        if (c == '%') { // Os dois caracteres seguintes representam um byte.
            // Exige dois algarismos hexadecimais depois de '%'.
            if (!text[0] || !text[1] || !isxdigit((unsigned char)text[0]) ||
                !isxdigit((unsigned char)text[1]))
                return -1; // Codificação inválida ou incompleta.
            char hex[] = {text[0], text[1], '\0'}; // Forma uma string com os dois dígitos.
            c = (unsigned char)strtol(hex, NULL, 16); // Converte de hexadecimal para byte.
            text += 2; // Salta os dois dígitos já usados.
        }
        if (c < 32 || c == 127) // Rejeita NUL e caracteres de controlo, como CR/LF.
            return -1; // Impede inserir novas linhas nos comandos FTP.
        *out++ = (char)c; // Escreve o caráter e avança a posição de saída.
    }
    *out = '\0'; // Marca o novo fim da string.
    return 0; // Conversão concluída.
}

/* Separa a URL em campos. Credenciais e porta são opcionais. Devolve 0 ou -1. */
static int parse_url(const char *text, Url *url)
{
    // Exige o prefixo FTP e um tamanho que caiba nos arrays.
    if (strncmp(text, "ftp://", 6) != 0 || strlen(text) >= SIZE)
        return -1; // URL inválida ou demasiado longa.
    char copy[SIZE]; // Cópia que podemos alterar sem mexer no argumento original.
    strcpy(copy, text + 6); // Copia a URL sem "ftp://".
    char *path = strchr(copy, '/'); // Procura o início do caminho remoto.
    if (!path || !path[1]) // Exige a barra e um caminho depois dela.
        return -1; // Falta o caminho do ficheiro.
    strcpy(url->path, path); // Guarda o caminho, incluindo a barra inicial.
    *path = '\0'; // Separa, na cópia, o servidor do caminho.

    strcpy(url->user, "anonymous"); // Utilizador por omissão.
    strcpy(url->password, "anonymous@"); // Password por omissão para acesso anónimo.
    char *host = copy; // Inicialmente, o servidor começa no início da cópia.
    char *at = strrchr(copy, '@'); // Procura o separador entre credenciais e servidor.
    if (at) { // Há credenciais explícitas na URL.
        *at = '\0'; // Termina a parte "user:password".
        char *password = strchr(copy, ':'); // Procura o separador da password.
        if (!password) // Neste formato, as credenciais exigem ':'.
            return -1; // Credenciais incompletas.
        *password++ = '\0'; // Termina o utilizador e avança para a password.
        strcpy(url->user, copy); // Guarda o utilizador indicado.
        strcpy(url->password, password); // Guarda a password indicada.
        host = at + 1; // O servidor começa depois de '@'.
    }

    url->port = 21; // Porta de controlo FTP por omissão.
    char *port = strchr(host, ':'); // Procura uma porta opcional depois do servidor.
    if (port) { // A URL contém "host:port".
        *port++ = '\0'; // Termina o host e avança para o número da porta.
        if (!*port || strspn(port, "0123456789") != strlen(port)) // Exige só dígitos.
            return -1; // Porta vazia ou com caracteres inválidos.
        char *end; // Recebe a posição onde a conversão do número terminou.
        errno = 0; // Limpa erros anteriores antes de converter.
        long value = strtol(port, &end, 10); // Converte o texto decimal em número.
        if (errno || *end || value < 1 || value > 65535) // Verifica conversão e intervalo.
            return -1; // A porta tem de estar entre 1 e 65535.
        url->port = (int)value; // Guarda a porta escolhida.
    }
    // Exige um host não vazio, com letras, números, pontos ou hífenes.
    if (!*host || strspn(host, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-") != strlen(host))
        return -1; // Nome de servidor inválido.
    strcpy(url->host, host); // Guarda o nome ou IPv4 do servidor.
    // Converte os códigos %XX e rejeita um utilizador vazio.
    if (decode(url->user) < 0 || decode(url->password) < 0 ||
        decode(url->path) < 0 || !url->user[0])
        return -1; // Um dos campos é inválido.
    url->filename = strrchr(url->path, '/') + 1; // Aponta para o nome após a última barra.
    // Rejeita nomes vazios, '.' e '..', além dos separadores indicados.
    if (!*url->filename || !strcmp(url->filename, ".") || !strcmp(url->filename, "..") ||
        strpbrk(url->filename, "\\:"))
        return -1; // Nome inadequado para o ficheiro local.
    return 0; // Todos os campos da URL ficaram preenchidos.
}

/* Liga por TCP a um IP e porta. Devolve o descritor do socket ou -1. */
static int connect_tcp(struct in_addr ip, int port)
{
    int connection = socket(AF_INET, SOCK_STREAM, 0); // Cria um socket IPv4 TCP.
    if (connection < 0) // socket devolve -1 se falhar.
        return -1; // Não foi possível criar o socket.
    struct sockaddr_in address = {0}; // Prepara o endereço, começando tudo a zero.
    address.sin_family = AF_INET; // Define a família IPv4.
    address.sin_addr = ip; // Define o IP de destino.
    address.sin_port = htons((unsigned short)port); // Converte a porta para ordem de rede.
    struct timeval timeout = {30, 0}; // Limite de espera: 30 segundos, 0 microssegundos.
    // Configura os timeouts de receção/envio e estabelece a ligação TCP.
    if (setsockopt(connection, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) < 0 || // Receção.
        setsockopt(connection, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) < 0 || // Envio.
        connect(connection, (struct sockaddr *)&address, sizeof(address)) < 0) { // Destino.
        close(connection); // Liberta o socket se alguma operação falhar.
        return -1; // Indica que não há ligação utilizável.
    }
    return connection; // O descritor identifica a ligação aberta.
}

/* Lê uma resposta FTP completa e devolve o código, ou -1 se falhar. */
static int read_reply(FILE *control, char *reply)
{
    // Lê uma linha; exige '\n' para confirmar que a linha veio completa.
    if (!fgets(reply, SIZE, control) || !strchr(reply, '\n'))
        return -1; // Leitura falhada ou linha demasiado longa.
    printf("< %s", reply); // Mostra a resposta recebida do servidor.
    int code = atoi(reply); // Converte os algarismos iniciais no código FTP.
    if (code < 100 || code > 599 || strlen(reply) < 4) // Verifica código e tamanho.
        return -1; // A resposta não tem o formato esperado.
    if (reply[3] != '-') // Sem hífen após o código, a resposta tem uma só linha.
        return reply[3] == ' ' || reply[3] == '\r' ? code : -1; // Valida o separador.

    char prefix[4]; // Espaço para os três algarismos e o terminador da string.
    memcpy(prefix, reply, 3); // Guarda o código inicial, por exemplo "220".
    prefix[3] = '\0'; // Termina a string do código.
    do { // Uma resposta iniciada por "220-" pode ter várias linhas.
        if (!fgets(reply, SIZE, control) || !strchr(reply, '\n')) // Lê a linha seguinte.
            return -1; // Falta uma linha completa da resposta.
        printf("< %s", reply); // Mostra também as linhas intermédias.
    // Continua até encontrar o mesmo código seguido de espaço ou CR.
    } while (strncmp(reply, prefix, 3) || (reply[3] != ' ' && reply[3] != '\r'));
    return code; // A resposta completa mantém o código da primeira linha.
}

/* Envia um comando com argumento opcional e lê a resposta. Devolve código ou -1. */
static int command(FILE *control, const char *name, const char *argument, char *reply)
{
    char text[SIZE + 16]; // Guarda o comando, o argumento e os terminadores.
    // Forma "COMANDO argumento\r\n"; FTP exige o fim de linha CRLF.
    int length = snprintf(text, sizeof(text), "%s%s%s\r\n",
                          name, argument ? " " : "", argument ? argument : ""); // Espaço só se houver argumento.
    printf("> %s\n", name); // Mostra apenas o comando; não expõe a password.
    for (int sent = 0; sent < length;) { // Repete até enviar todos os bytes.
        // fileno obtém o socket; text + sent aponta para os bytes ainda por enviar.
        int n = (int)send(fileno(control), text + sent, (size_t)(length - sent), 0);
        if (n < 0 && errno == EINTR) // Um sinal interrompeu o envio.
            continue; // Volta a tentar enviar os mesmos bytes.
        if (n <= 0) // Não foi possível continuar o envio.
            return -1; // Indica erro ao chamador.
        sent += n; // Soma os bytes aceites nesta chamada; send pode enviar só uma parte.
    }
    return read_reply(control, reply); // Aguarda e devolve a resposta ao comando.
}

/* Autentica o utilizador. Devolve 1 em caso de sucesso e 0 em caso de falha. */
static int login(FILE *control, const Url *url)
{
    char reply[SIZE]; // Guarda o texto das respostas de autenticação.
    int code = command(control, "USER", url->user, reply); // Envia o utilizador.
    if (code == 331) // 331 significa que o servidor pede a password.
        code = command(control, "PASS", url->password, reply); // Envia a password.
    return code == 230; // 230 confirma o login; USER também pode recebê-lo diretamente.
}

/* Ativa PASV e abre a ligação de dados. Devolve o socket ou -1. */
static int open_data(FILE *control, struct in_addr ip)
{
    char reply[SIZE], end; // Guarda a resposta e o caráter após o último número.
    unsigned int h1, h2, h3, h4, p1, p2; // Quatro números do IP e dois da porta.
    if (command(control, "PASV", NULL, reply) != 227) // Pede modo passivo; espera 227.
        return -1; // O servidor não confirmou o modo passivo.
    char *tuple = strchr(reply, '('); // Procura o início de "(h1,h2,h3,h4,p1,p2)".
    // Extrai seis números e ')'; verifica que cada número cabe num byte.
    if (!tuple || sscanf(tuple, "(%u,%u,%u,%u,%u,%u%c",
                         &h1, &h2, &h3, &h4, &p1, &p2, &end) != 7 || // Exige sete valores lidos.
        end != ')' || h1 > 255 || h2 > 255 || h3 > 255 || h4 > 255 || // Valida o IP e o fecho.
        p1 > 255 || p2 > 255 || p1 * 256 + p2 == 0) // Valida os bytes e rejeita a porta zero.
        return -1; // Resposta PASV inválida.
    // Mantém o IP do controlo, evitando IPs privados anunciados atrás de NAT.
    return connect_tcp(ip, (int)(p1 * 256 + p2)); // Calcula a porta e liga-se para receber dados.
}

/* Descarrega para a pasta atual. Devolve 1 se correr bem; remove o ficheiro se falhar. */
static int download_file(FILE *control, int data, const Url *url)
{
    FILE *file = fopen(url->filename, "wbx"); // Escrita binária; 'x' impede substituir um ficheiro.
    if (!file) { // A criação do ficheiro falhou.
        perror(url->filename); // Mostra o erro do sistema associado ao ficheiro.
        return 0; // Não houve download bem-sucedido.
    }
    char reply[SIZE], buffer[65536]; // Texto de controlo e bloco de dados de 64 KiB.
    const char *error = "pedido RETR"; // Fase a indicar se o pedido falhar.
    int code = command(control, "RETR", url->path, reply); // Pede o ficheiro remoto.
    if (code != 125 && code != 150) // Ambos os códigos indicam que a transferência pode começar.
        goto finish; // Salta para o fecho e tratamento do ficheiro incompleto.

    error = "transferencia de dados"; // Atualiza a fase em que estamos.
    int n; // Número de bytes recebidos em cada chamada.
    while ((n = (int)recv(data, buffer, sizeof(buffer), 0)) > 0) { // Recebe um bloco de cada vez.
        if (fwrite(buffer, 1, (size_t)n, file) != (size_t)n) // Guarda exatamente os bytes recebidos.
            goto finish; // A escrita falhou ou ficou incompleta.
    }
    if (n < 0) // recv negativo indica erro; zero indica fim do fluxo de dados.
        goto finish; // Não considera o ficheiro completo.
    error = "confirmacao da transferencia"; // Falta confirmar o sucesso pelo controlo.
    code = read_reply(control, reply); // Lê a resposta final na ligação de controlo.
    if (code == 226 || code == 250) // Códigos finais de sucesso aceites.
        error = NULL; // NULL passa a significar que não foi detetado erro.

finish: // Ponto comum de saída, também usado em caso de falha.
    if (fclose(file) != 0) // Fecha o ficheiro e verifica a escrita dos dados pendentes.
        error = "gravacao do ficheiro"; // O erro pode aparecer apenas ao fechar.
    if (error) { // Se ainda há uma fase de erro, o download falhou.
        fprintf(stderr, "Erro: %s.\n", error); // Indica onde ocorreu a falha.
        remove(url->filename); // Tenta apagar o ficheiro incompleto que criámos.
    }
    return error == NULL; // Devolve 1 sem erro, ou 0 com erro.
}

/* Ponto de entrada: coordena a URL, o login, o download e o fecho das ligações. */
int main(int argc, char **argv)
{
    Url url; // Guarda os dados extraídos da URL.
    // argc conta também o nome do programa: esperamos o programa e uma URL.
    check(argc == 2 && parse_url(argv[1], &url) == 0,
          "Uso: ./download ftp://[user:password@]host[:port]/path"); // Mostra o formato se falhar.
    signal(SIGPIPE, SIG_IGN); // Evita terminar por sinal ao enviar para uma ligação fechada.

    /* 1. Resolver o nome e ligar ao servidor. */
    struct hostent *host = gethostbyname(url.host); // Obtém os IPs associados ao nome do servidor.
    check(host != NULL, "resolucao DNS"); // Confirma que a resolução teve sucesso.
    struct in_addr ip; // Guarda o IPv4 escolhido.
    memcpy(&ip, host->h_addr_list[0], sizeof(ip)); // Copia o primeiro IP devolvido.
    int connection = connect_tcp(ip, url.port); // Abre a ligação TCP de controlo.
    check(connection >= 0, "ligacao de controlo"); // Confirma que o socket ficou ligado.
    FILE *control = fdopen(connection, "r"); // Permite ler linhas do socket com fgets.
    check(control != NULL, "abertura do controlo"); // Confirma a criação do stream de leitura.

    /* 2. Receber a saudacao e autenticar. */
    char reply[SIZE]; // Guarda as respostas de controlo.
    int code = read_reply(control, reply); // Lê a saudação inicial do servidor.
    if (code == 120) // 120 indica que o serviço ainda vai ficar pronto.
        code = read_reply(control, reply); // Aguarda a saudação seguinte.
    check(code == 220, "saudacao do servidor"); // 220 indica que o serviço está pronto.
    check(login(control, &url), "autenticacao"); // Autentica com USER e, se necessário, PASS.

    /* 3. Selecionar modo binario e abrir a ligacao de dados. */
    check(command(control, "TYPE", "I", reply) == 200, "modo binario"); // Preserva os bytes do ficheiro.
    int data = open_data(control, ip); // Pede PASV e abre o segundo socket, para os dados.
    check(data >= 0, "modo passivo / ligacao de dados"); // Verifica essa ligação.

    /* 4. Descarregar e terminar. */
    check(download_file(control, data, &url), "download do ficheiro"); // Recebe e guarda o ficheiro.
    close(data); // Liberta o socket de dados.
    if (command(control, "QUIT", NULL, reply) != 221) // Pede o fim da sessão; espera 221.
        fprintf(stderr, "Aviso: o servidor nao confirmou QUIT.\n"); // O download já terminou.
    fclose(control); // Fecha o stream e o socket de controlo que lhe está associado.
    printf("Download concluido: %s\n", url.filename); // Informa qual foi o ficheiro guardado.
    return EXIT_SUCCESS; // Termina com código de sucesso (zero).
}
