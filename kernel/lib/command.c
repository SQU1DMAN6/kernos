#include "../include/command.h"
#include "../include/status.h"
#include "../include/string.h"

static size_t path_reference (
    const char *text
)
{
    if (strncmp(text, "{PATH}", 6))
    {
        return 6;
    }
    if (strncmp(text, "PATH", 4))
    {
        char next = text[4];
        if (!((next >= 'a' && next <= 'z') ||
              (next >= 'A' && next <= 'Z') ||
              (next >= '0' && next <= '9') || next == '_'))
        {
            return 4;
        }
    }
    return 0;
}

int command_parse (
    const char *in,
    char *args[],
    int argument_limit,
    char *output,
    size_t capacity,
    const char *path_value
)
{
    int count = 0;
    char *out = output;
    const char *limit = output + capacity;
    while (*in)
    {
        while (*in == ' ' || *in == '\t')
        {
            in++;
        }
        if (!*in)
        {
            break;
        }
        if (count == argument_limit)
        {
            return K_INVALID;
        }
        args[count++] = out;
        char quote = 0;
        while (*in &&
               (quote || (*in != ' ' && *in != '\t')))
        {
            char c = *in++;
            if (c == quote)
            {
                quote = 0;
                continue;
            }
            if (!quote && (c == '"' || c == '\''))
            {
                quote = c;
                continue;
            }
            if (c == '\\' &&
                (!quote || (quote == '"' &&
                            (*in == '"' || *in == '\\' ||
                             *in == '$'))))
            {
                if (!*in)
                {
                    return K_INVALID;
                }
                c = *in++;
            }
            else if (c == '$' && quote != '\'')
            {
                size_t reference = path_reference(in);
                if (reference)
                {
                    const char *value = path_value;
                    size_t length = strlen(value);
                    if (length >= (size_t)(limit - out))
                    {
                        return K_RANGE;
                    }
                    memcpy(out, value, length);
                    out += length;
                    in += reference;
                    continue;
                }
            }
            if (out == limit)
            {
                return K_RANGE;
            }
            *out++ = c;
        }
        if (quote)
        {
            return K_INVALID;
        }
        if (out == limit)
        {
            return K_RANGE;
        }
        *out++ = 0;
    }
    return count;
}

static void write_number (
    const command_console_t *console, uint64_t value
)
{
    char text[21];
    unsigned i = sizeof(text) - 1;
    text[i] = 0;
    do
    {
        text[--i] = '0' + value % 10;
        value /= 10;
    } while (value);
    console->write(console->context, text + i);
}

int command_builtin (
    const command_console_t *console,
    int argc,
    char *argv[],
    int *status
)
{
    const char *cmd = argv[0];
    void *ctx = console->context;
    *status = 0;
    if (strcmp(cmd, "echo"))
    {
        for (int i = 1; i < argc; i++)
        {
            if (i > 1)
            {
                console->write(ctx, " ");
            }
            console->write(ctx, argv[i]);
        }
        console->write(ctx, "\n");
    }
    else if (argc == 1 && strcmp(cmd, "clear"))
    {
        console->clear(ctx);
    }
    else if (argc == 1 && strcmp(cmd, "pwd"))
    {
        char path[FS_MAX_PATH];
        *status = console->pwd(ctx, path);
        if (!*status)
        {
            console->write(ctx, path);
            console->write(ctx, "\n");
        }
    }
    else if (argc == 2 && strcmp(cmd, "cd"))
    {
        *status = console->cd(ctx, argv[1]);
    }
    else if (argc == 2 && strcmp(cmd, "cat"))
    {
        *status = console->cat(ctx, argv[1]);
    }
    else if (argc == 2 && strcmp(cmd, "setpath"))
    {
        *status = console->set_path(ctx, argv[1]);
    }
    else if (argc <= 2 && strcmp(cmd, "ls"))
    {
        uint64_t cookie = 0;
        fs_info_t info;
        while ((*status =
                    console->readdir(ctx,
                                     argc == 2 ? argv[1]
                                               : ".",
                                     &cookie,
                                     &info)) > 0)
        {
            console->write(ctx,
                           info.type == FS_DIRECTORY
                               ? "[D] "
                               : "[*] ");
            console->write(ctx, info.name);
            console->write(ctx, "\n");
        }
    }
    else if (argc == 2 && strcmp(cmd, "stat"))
    {
        fs_info_t info;
        *status = console->stat(ctx, argv[1], &info);
        if (!*status)
        {
            console->write(ctx,
                           info.type == FS_DIRECTORY
                               ? "Directory  "
                               : "File  ");
            write_number(console, info.size);
            console->write(ctx,
                           info.readonly
                               ? " bytes  Read-only\n"
                               : " bytes  Read/write\n");
        }
    }
    else
    {
        return 0;
    }
    return 1;
}
