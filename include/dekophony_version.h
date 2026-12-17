/* Product version of dekophony_core and dekophony.
 *
 * This file is the single source of truth: CMakeLists.txt reads these numbers for
 * project(VERSION ...), dekophony_version_string() returns DEKOPHONY_VERSION_STRING, and the
 * release workflow refuses a tag that does not match it.  Bump the three numbers
 * and the string together, then tag the commit with v<DEKOPHONY_VERSION_STRING>.
 */
#ifndef DEKOPHONY_VERSION_H
#define DEKOPHONY_VERSION_H

#define DEKOPHONY_PRODUCT_NAME "Dekophony"

#define DEKOPHONY_VERSION_MAJOR 2
#define DEKOPHONY_VERSION_MINOR 0
#define DEKOPHONY_VERSION_PATCH 0
#define DEKOPHONY_VERSION_STRING "2.0.0"

#endif /* DEKOPHONY_VERSION_H */
