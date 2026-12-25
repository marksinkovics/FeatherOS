/* The /opt/bin/ssh and /opt/bin/ssh-keygen of the Dropbear implementation (docs/plans/d7-ssh.md,
   "ssh contract"): translates the contract's command line to dbclient and dropbearkey and passes the
   exit status on. exec is ENOSYS here, so it spawns and waits. Built twice, with and without
   -DSSH_KEYGEN. */
#include <errno.h>
#include <fcntl.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define IMPL "/opt/lib/ssh/dropbear/"

extern char** environ;

static int Wait(pid_t pid)
{
    int status = 0;
    while (waitpid(pid, &status, 0) < 0)
    {
        if (errno != EINTR)
        {
            return 255;
        }
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : 255;
}

#ifndef SSH_KEYGEN

static int KnownOption(const char* option)
{
    static const char* const names[] = {"BatchMode", "Port", "User", "IdentityFile",
                                        "StrictHostKeyChecking"};
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++)
    {
        const size_t length = strlen(names[i]);
        if (strncasecmp(option, names[i], length) == 0 &&
            (option[length] == '=' || option[length] == ' '))
        {
            return 1;
        }
    }
    return 0;
}

int main(int argc, char** argv)
{
    char** arguments = calloc((size_t)argc + 2, sizeof(char*));
    if (arguments == NULL)
    {
        return 255;
    }
    size_t count = 0;
    arguments[count++] = (char*)IMPL "dbclient";
    int i = 1;
    for (; i < argc; i++)
    {
        const char* argument = argv[i];
        if (argument[0] != '-' || argument[1] == '\0')
        {
            break;
        }
        if (strcmp(argument, "--") == 0)
        {
            i++;
            break;
        }
        if (strcmp(argument, "-4") == 0 || strcmp(argument, "-6") == 0)
        {
            continue;
        }
        if (strcmp(argument, "-p") == 0 || strcmp(argument, "-i") == 0 ||
            strcmp(argument, "-l") == 0 || strcmp(argument, "-o") == 0)
        {
            if (i + 1 >= argc)
            {
                fprintf(stderr, "ssh: option %s needs a value\n", argument);
                return 255;
            }
            const char* value = argv[++i];
            if (argument[1] == 'o' && !KnownOption(value))
            {
                continue;
            }
            arguments[count++] = (char*)argument;
            arguments[count++] = (char*)value;
            continue;
        }
        if (strcmp(argument, "-T") == 0 || strcmp(argument, "-y") == 0 ||
            strcmp(argument, "-q") == 0 || strcmp(argument, "-t") == 0)
        {
            arguments[count++] = (char*)argument;
            continue;
        }
        fprintf(stderr, "ssh: option %s is not supported\n", argument);
        return 255;
    }
    for (; i < argc; i++)
    {
        arguments[count++] = argv[i];
    }
    arguments[count] = NULL;
    pid_t pid = 0;
    if (posix_spawn(&pid, arguments[0], NULL, NULL, arguments, environ) != 0)
    {
        fprintf(stderr, "ssh: cannot start %s\n", arguments[0]);
        return 255;
    }
    return Wait(pid);
}

#else

static int Usage(void)
{
    fprintf(stderr, "usage: ssh-keygen -t ed25519 -f file -N \"\"\n");
    return 2;
}

int main(int argc, char** argv)
{
    const char* type = NULL;
    const char* file = NULL;
    const char* passphrase = NULL;
    for (int i = 1; i < argc; i++)
    {
        if (strcmp(argv[i], "-q") == 0)
        {
            continue;
        }
        if (i + 1 >= argc)
        {
            return Usage();
        }
        if (strcmp(argv[i], "-t") == 0)
        {
            type = argv[++i];
        }
        else if (strcmp(argv[i], "-f") == 0)
        {
            file = argv[++i];
        }
        else if (strcmp(argv[i], "-N") == 0)
        {
            passphrase = argv[++i];
        }
        else
        {
            return Usage();
        }
    }
    if (type == NULL || strcmp(type, "ed25519") != 0 || file == NULL || passphrase == NULL ||
        passphrase[0] != '\0')
    {
        return Usage();
    }

    int output[2];
    if (pipe(output) != 0)
    {
        return 255;
    }
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, output[1], STDOUT_FILENO);
    posix_spawn_file_actions_addclose(&actions, output[0]);
    char* const arguments[] = {(char*)IMPL "dropbearkey", (char*)"-t", (char*)"ed25519",
                               (char*)"-f", (char*)file, NULL};
    pid_t pid = 0;
    if (posix_spawn(&pid, arguments[0], &actions, NULL, arguments, environ) != 0)
    {
        fprintf(stderr, "ssh-keygen: cannot start %s\n", arguments[0]);
        return 255;
    }
    close(output[1]);
    char text[2048];
    size_t used = 0;
    ssize_t got;
    while (used < sizeof text - 1 &&
           (got = read(output[0], text + used, sizeof text - 1 - used)) > 0)
    {
        used += (size_t)got;
    }
    close(output[0]);
    text[used] = '\0';
    const int status = Wait(pid);
    if (status != 0)
    {
        return status;
    }
    char* line = strstr(text, "ssh-ed25519 ");
    if (line == NULL)
    {
        fprintf(stderr, "ssh-keygen: no public key in the output of dropbearkey\n");
        return 255;
    }
    char* end = strchr(line, '\n');
    if (end != NULL)
    {
        *end = '\0';
    }
    char name[1024];
    snprintf(name, sizeof name, "%s.pub", file);
    FILE* pub = fopen(name, "w");
    if (pub == NULL || fprintf(pub, "%s\n", line) < 0 || fclose(pub) != 0)
    {
        fprintf(stderr, "ssh-keygen: cannot write %s\n", name);
        return 255;
    }
    chmod(file, 0600);
    return 0;
}

#endif
