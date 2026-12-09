#include <limits.h>
#include <stddef.h>
#include <stdint.h>

#include "../kernos.h"

#define EXPR_LIMIT 512

typedef struct
{
    const char *text;
    size_t position;
    int error;
} parser_t;

enum
{
    PARSE_OK = 0,
    PARSE_SYNTAX,
    PARSE_OVERFLOW,
    PARSE_DIVZERO
};

/* ---------------------------------------------------------
   Output
   ---------------------------------------------------------
 */

static void write_text (
    const char *text, size_t length
)
{
    kernos_call(KERNOS_WRITE, 1, text, length);
}

static void write_error (
    const char *text
)
{
    size_t length = 0;

    while (text[length])
    {
        length++;
    }

    kernos_call(KERNOS_WRITE, 2, text, length);
    kernos_call(KERNOS_WRITE, 2, "\n", 1);
}

static void write_integer (
    int64_t value
)
{
    char buffer[24];
    size_t length = 0;
    uint64_t magnitude;

    if (value < 0)
    {
        write_text("-", 1);
        magnitude = (uint64_t)(-(value + 1)) + 1;
    }
    else
    {
        magnitude = (uint64_t)value;
    }

    do
    {
        buffer[length++] = '0' + magnitude % 10;
        magnitude /= 10;
    } while (magnitude);

    while (length)
    {
        write_text(&buffer[--length], 1);
    }

    write_text("\n", 1);
}

/* ---------------------------------------------------------
   Parser utilities
   ---------------------------------------------------------
 */

static void skip_spaces (
    parser_t *p
)
{
    while (p->text[p->position] == ' ' ||
           p->text[p->position] == '\t' ||
           p->text[p->position] == '\n' ||
           p->text[p->position] == '\r')
    {
        p->position++;
    }
}

static char peek (
    parser_t *p
)
{
    skip_spaces(p);
    return p->text[p->position];
}

/* ---------------------------------------------------------
   Grammar

   expression = term { ('+' | '-') term }
   term       = unary { ('*' | '/' | '%') unary }
   unary      = ('+' | '-') unary | primary
   primary    = integer | '(' expression ')'
   ---------------------------------------------------------
 */

static int64_t parse_expression (parser_t *p);

static int64_t parse_primary (
    parser_t *p
)
{
    char c = peek(p);

    if (c == '(')
    {
        p->position++;

        int64_t value = parse_expression(p);

        if (p->error)
        {
            return 0;
        }

        if (peek(p) != ')')
        {
            p->error = PARSE_SYNTAX;
            return 0;
        }

        p->position++;
        return value;
    }

    if (c < '0' || c > '9')
    {
        p->error = PARSE_SYNTAX;
        return 0;
    }

    uint64_t value = 0;

    while ((c = p->text[p->position]) >= '0' && c <= '9')
    {
        unsigned digit = c - '0';

        if (value > ((uint64_t)INT64_MAX - digit) / 10)
        {
            p->error = PARSE_OVERFLOW;
            return 0;
        }

        value = value * 10 + digit;
        p->position++;
    }

    return (int64_t)value;
}

static int64_t parse_unary (
    parser_t *p
)
{
    char c = peek(p);

    if (c == '+')
    {
        p->position++;
        return parse_unary(p);
    }

    if (c == '-')
    {
        p->position++;

        int64_t value = parse_unary(p);

        if (p->error)
        {
            return 0;
        }

        return -value;
    }

    return parse_primary(p);
}

static int64_t parse_term (
    parser_t *p
)
{
    int64_t value = parse_unary(p);

    while (!p->error)
    {
        char op = peek(p);

        if (op != '*' && op != '/' && op != '%')
        {
            break;
        }

        p->position++;

        int64_t right = parse_unary(p);

        if (p->error)
        {
            return 0;
        }

        int64_t result;

        switch (op)
        {
        case '*':
            if (__builtin_mul_overflow(value,
                                       right,
                                       &result))
            {
                p->error = PARSE_OVERFLOW;
                return 0;
            }
            break;

        case '/':
        case '%':
            if (!right)
            {
                p->error = PARSE_DIVZERO;
                return 0;
            }

            if (value == INT64_MIN && right == -1)
            {
                p->error = PARSE_OVERFLOW;
                return 0;
            }

            result =
                op == '/' ? value / right : value % right;
            break;

        default:
            p->error = PARSE_SYNTAX;
            return 0;
        }

        value = result;
    }

    return value;
}

static int64_t parse_expression (
    parser_t *p
)
{
    int64_t value = parse_term(p);

    while (!p->error)
    {
        char op = peek(p);

        if (op != '+' && op != '-')
        {
            break;
        }

        p->position++;

        int64_t right = parse_term(p);

        if (p->error)
        {
            return 0;
        }

        int64_t result;

        if (op == '+')
        {
            if (__builtin_add_overflow(value,
                                       right,
                                       &result))
            {
                p->error = PARSE_OVERFLOW;
                return 0;
            }
        }
        else
        {
            if (__builtin_sub_overflow(value,
                                       right,
                                       &result))
            {
                p->error = PARSE_OVERFLOW;
                return 0;
            }
        }

        value = result;
    }

    return value;
}

/* ---------------------------------------------------------
   Evaluation
   ---------------------------------------------------------
 */

static int evaluate (
    const char *text, int64_t *result
)
{
    parser_t parser = {
        .text = text, .position = 0, .error = PARSE_OK};

    *result = parse_expression(&parser);

    if (parser.error)
    {
        return parser.error;
    }

    if (peek(&parser) != '\0')
    {
        return PARSE_SYNTAX;
    }

    return PARSE_OK;
}

/* ---------------------------------------------------------
   Main
   ---------------------------------------------------------
 */

int main (
    int argc, char **argv
)
{
    if (argc < 2)
    {
        write_error("Usage: kcalc <expression>");
        return 1;
    }

    char expression[EXPR_LIMIT];
    size_t length = 0;

    /*
     * Join arguments so both forms work:
     *
     * kcalc "2 + 3 * 4"
     * kcalc 2 + 3 * 4
     */

    for (int i = 1; i < argc; i++)
    {
        if (i > 1)
        {
            if (length + 1 >= sizeof(expression))
            {
                write_error("Error: expression too long");
                return 1;
            }

            expression[length++] = ' ';
        }

        for (size_t j = 0; argv[i][j]; j++)
        {
            if (length + 1 >= sizeof(expression))
            {
                write_error("Error: expression too long");
                return 1;
            }

            expression[length++] = argv[i][j];
        }
    }

    expression[length] = '\0';

    int64_t result = 0;
    int status = evaluate(expression, &result);

    switch (status)
    {
    case PARSE_OK:
        write_integer(result);
        return 0;

    case PARSE_SYNTAX:
        write_error("Error: invalid expression");
        break;

    case PARSE_OVERFLOW:
        write_error("Error: integer overflow");
        break;

    case PARSE_DIVZERO:
        write_error("Error: division by zero");
        break;

    default:
        write_error("Error: unknown evaluator failure");
        break;
    }

    return 1;
}
