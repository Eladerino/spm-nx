#pragma once

// Which of the port's own features a build carries. The Switch port added its menu pages,
// defaults and fixes behind __SWITCH__; the ones that are not about the console's hardware
// belong to every version of this port, so they are gated here instead.
//
//   SPM_PORT_UI   the port's own Options menu (Notebook look, section headings, Developer and
//                 Diagnostics pages, the pad table) and the settings that go with it.
//   SPM_TOUCH_UI  the menu is worked with a finger: the two touch looks, drags and taps.
//
// __SWITCH__ stays on whatever is only true of the console: libnx, deko3d, its SD card paths
// and its wording. A host test may define SPM_HOST_PORT_UI to compile the phone's version.
#if defined(__ANDROID__) || defined(SPM_HOST_PORT_UI)
#define SPM_PORT_UI 1
#define SPM_TOUCH_UI 1
#elif defined(__SWITCH__)
#define SPM_PORT_UI 1
#define SPM_TOUCH_UI 0
#else
#define SPM_PORT_UI 0
#define SPM_TOUCH_UI 0
#endif
