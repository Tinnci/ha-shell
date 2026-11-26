#pragma once

#include <adwaita.h>

typedef struct _HaShellApp HaShellApp;

HaShellApp *ha_shell_app_new (gboolean windowed);
int ha_shell_app_run (HaShellApp *shell, int argc, char **argv);
void ha_shell_app_free (HaShellApp *shell);
