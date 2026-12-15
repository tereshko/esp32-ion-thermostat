#ifndef PANEL_FW_VERSION_H
#define PANEL_FW_VERSION_H

/* Increment this number before compiling a new panel firmware version
 * for upload (USB or OTA) or release. A retry of the same binary uses
 * the same number. The boot banner, About, and CI read this constant. */
#define PANEL_FW_BUILD 40

#define PANEL_FW_STRINGIFY_INNER(x) #x
#define PANEL_FW_STRINGIFY(x) PANEL_FW_STRINGIFY_INNER(x)
#define PANEL_FW_VERSION_TEXT "panel-fw build " PANEL_FW_STRINGIFY(PANEL_FW_BUILD)

#endif /* PANEL_FW_VERSION_H */
