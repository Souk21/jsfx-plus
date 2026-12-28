/*
 * JSFX
 * License: LGPL
 *
 * live server for external tools
 */

#ifndef _JSFX_LIVE_SERVER_H_
#define _JSFX_LIVE_SERVER_H_

class SX_Instance;

// these wrap the sx_* functions of the same name, for use in JesusonicAPI. not used by ReaJS
void live_provideAPIFunctionGetter(void *(*getFunc)(const char *name));
SX_Instance *live_createInstance(const char *dir_root, const char *effect_name, bool *wantWak);
void live_destroyInstance(SX_Instance *sx);

#endif
