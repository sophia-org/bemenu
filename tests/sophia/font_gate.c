#include "../../lib/renderers/sophia/fonts.h"
#include <unistd.h>

struct bm_sophia_fonts *__real_bm_sophia_fonts_new(const char *const *, size_t);

/* The peer decides when discovery can finish, independently of the 9P socket. */
struct bm_sophia_fonts *__wrap_bm_sophia_fonts_new(const char *const *dirs, size_t count)
{
    char byte;
    if (write(STDOUT_FILENO, "F", 1) != 1 ||
        read(STDIN_FILENO, &byte, 1) != 1 || byte != 'G') return NULL;
    return __real_bm_sophia_fonts_new(dirs, count);
}
