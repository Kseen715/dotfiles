/* lib/yaml.c -- the one translation unit that defines the vendored YAML
 * parser (thirdparty/yaml.h, a single-header library). Every other unit
 * includes the header for its declarations only, so the 13k lines of
 * upstream are compiled once here and cached, not with each of their
 * rebuilds.
 */
#define YAML_IMPLEMENTATION
#include "../thirdparty/yaml.h"
