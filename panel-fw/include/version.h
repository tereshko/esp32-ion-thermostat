#ifndef PANEL_FW_VERSION_H
#define PANEL_FW_VERSION_H

/* Panel firmware versioning rule (owner, 2026-12-10): the build
 * number IS the number of the pull request that produced the
 * firmware. Every panel-fw PR bumps this constant to its own PR
 * number in the same commit; docs-only PRs do not touch it. The
 * boot banner and About screen both read this one constant. */
#define PANEL_FW_BUILD 25

#define PANEL_FW_STRINGIFY_INNER(x) #x
#define PANEL_FW_STRINGIFY(x) PANEL_FW_STRINGIFY_INNER(x)
#define PANEL_FW_VERSION_TEXT "panel-fw build " PANEL_FW_STRINGIFY(PANEL_FW_BUILD)

#endif /* PANEL_FW_VERSION_H */
