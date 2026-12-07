// libslic3r calls nanosvg (Format/svg.cpp, NSVGUtils.cpp), but nanosvg's
// implementation is compiled into the GUI library (slic3r/GUI/BitmapCache.cpp).
// The profile validator doesn't link the GUI, so it compiles the parser itself.
#define NANOSVG_IMPLEMENTATION
#include "nanosvg/nanosvg.h"
