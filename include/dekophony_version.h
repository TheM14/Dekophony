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

#define DEKOPHONY_VERSION_MAJOR 1
#define DEKOPHONY_VERSION_MINOR 3
#define DEKOPHONY_VERSION_PATCH 4
#define DEKOPHONY_VERSION_STRING "1.3.4"

#endif /* DEKOPHONY_VERSION_H */
