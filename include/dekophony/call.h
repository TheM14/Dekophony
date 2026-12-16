#pragma once

#if defined(_WIN32)
  #define DEKOPHONY_CALL __cdecl
#else
  #define DEKOPHONY_CALL
#endif
