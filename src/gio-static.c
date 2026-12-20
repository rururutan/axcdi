/** @file gio-static.c
 *  @brief Keep the static GIO build unloadable on Windows.
 */
#include <glib.h>

/* GIO's Windows application-association initializer starts a worker and
 * permanently pins its containing module, even in a static build. axcdi
 * only uses GIO streams and never calls the application-association APIs.
 * Intercept the reference from GIO's startup code at link time. */
void __wrap_gio_win32_appinfo_init(gboolean lazy)
{
    (void)lazy;
}
