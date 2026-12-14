#include <stdlib.h>

#include "core/utf8_path.h"
#include "ui/app.h"

int main(int argc, char **argv)
{
#ifdef _WIN32
    /* CRT 按 ANSI 代码页转换命令行；应用内部统一使用 UTF-8。 */
    char *path = argc > 1 ? ww_ansi_to_utf8(argv[1]) : NULL;
    int result = ww_app_run(path);
    free(path);
    return result;
#else
    return ww_app_run(argc > 1 ? argv[1] : NULL);
#endif
}
