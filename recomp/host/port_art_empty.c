/* Empty built-in overlay-art table for builds without the separate port_art package.
 * The Android app can still load replacement images from the game's port/ directory. */
#include <stddef.h>
struct ov_embedded_entry { const char *name; const unsigned char *data; size_t size; };
const struct ov_embedded_entry ov_embedded[] = {{NULL, NULL, 0}};
