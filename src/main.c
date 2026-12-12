#include "ui/app.h"

int main(int argc, char **argv)
{
    const char *path = argc > 1 ? argv[1] : NULL;
    return ww_app_run(path);
}
