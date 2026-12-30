#pragma once

#if defined(XV_STATIC)
#define XV_API
#elif defined(_WIN32)
#if defined(XV_MEDIA_BUILD)
#define XV_API __declspec(dllexport)
#else
#define XV_API __declspec(dllimport)
#endif
#else
#define XV_API __attribute__((visibility("default")))
#endif
