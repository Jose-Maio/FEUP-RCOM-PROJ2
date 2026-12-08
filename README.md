# RCOM - Parte 1: download FTP

Um ficheiro C, com funcoes pequenas para cada etapa. Corre em Linux ou no Ubuntu/WSL.

## Compilar e executar

```sh
make
./download 'ftp://ftp.netlab.fe.up.pt/pub/teste.txt'
```

Com autenticacao:

```sh
./download 'ftp://rcom:rcom@ftp.netlab.fe.up.pt/var/ftp/pub/teste.txt'
```

Servidor publico indicado para teste:

```sh
./download 'ftp://demo:password@test.rebex.net/readme.txt'
```

No Windows, abre o Ubuntu/WSL na pasta do projeto e usa os mesmos comandos.
O NetLab so esta acessivel na rede do laboratorio, com a experiencia 6 configurada.

## Como explicar o codigo

O `main` segue quatro etapas: ligar, autenticar, preparar os dados e descarregar.

| Funcao | Tarefa |
| --- | --- |
| `parse_url` | Separa servidor, credenciais e caminho. |
| `decode` | Converte caracteres como `%20` em espacos. |
| `connect_tcp` | Abre uma ligacao TCP para um IP e uma porta. |
| `read_reply` | Le uma resposta FTP e devolve o codigo numerico. |
| `command` | Envia um comando e recebe a resposta. |
| `login` | Envia `USER` e, se necessario, `PASS`. |
| `open_data` | Envia `PASV` e abre a ligacao de dados. |
| `download_file` | Envia `RETR`, guarda o ficheiro e verifica o fim. |
| `check` | Termina com uma mensagem se uma etapa falhar. |

A ligacao de **controlo** transporta comandos e respostas. A ligacao de **dados**
transporta o ficheiro. `PASV` fornece a porta dos dados: `p1 * 256 + p2`.
`TYPE I` seleciona transferencia binaria, preservando os bytes do ficheiro.

Sem credenciais, usa `anonymous:anonymous@`. Guarda o ficheiro na pasta atual:
`/pub/teste.txt` passa a `teste.txt`. Recusa substituir ficheiros existentes;
remove o ficheiro criado se detetar uma falha no download.

