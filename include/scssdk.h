/*
 * scssdk.h
 *
 * Minimal, self contained recreation of the SCS Telemetry SDK "core" header as
 * shipped with Euro Truck Simulator 2 v1.3.0 (telemetry SDK v1.0).
 *
 * The definitions below are binary compatible with the official SDK v1.0 for
 * win_x86.  They are provided so this project compiles out of the box; if you
 * drop the official headers from the SCS modding tools into include/ this file
 * can simply be replaced.
 *
 * License: zlib (same spirit as the official SDK).
 */

#ifndef SCSSDK_H
#define SCSSDK_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------------- */
/* Calling conventions / export helpers                                      */
/* ------------------------------------------------------------------------- */

#if defined(_WIN32) || defined(_WIN64)
# ifndef SCSAPI_CALL
#  define SCSAPI_CALL __stdcall
# endif
# ifndef SCSAPI_VOID
#  define SCSAPI_VOID SCSAPI_CALL void
# endif
# ifndef SCSAPI_RESULT
#  define SCSAPI_RESULT SCSAPI_CALL scs_result_t
# endif
#else
# ifndef SCSAPI_CALL
#  define SCSAPI_CALL
# endif
# ifndef SCSAPI_VOID
#  define SCSAPI_VOID void
# endif
# ifndef SCSAPI_RESULT
#  define SCSAPI_RESULT scs_result_t
# endif
#endif

/* ------------------------------------------------------------------------- */
/* Basic integer types                                                       */
/* ------------------------------------------------------------------------- */

typedef uint8_t  scs_u8_t;
typedef int8_t   scs_s8_t;
typedef uint16_t scs_u16_t;
typedef int16_t  scs_s16_t;
typedef uint32_t scs_u32_t;
typedef int32_t  scs_s32_t;
typedef uint64_t scs_u64_t;
typedef int64_t  scs_s64_t;
typedef float    scs_float_t;
typedef double   scs_double_t;

/* A utf8 encoded, zero terminated string owned by the game. */
typedef const char *scs_string_t;

/* Opaque context pointer handed back to telemetry callbacks. */
typedef void *scs_context_t;

/* ------------------------------------------------------------------------- */
/* Result codes                                                              */
/* ------------------------------------------------------------------------- */

typedef scs_u32_t scs_result_t;

#define SCS_RESULT_ok                   0u
#define SCS_RESULT_unsupported          1u
#define SCS_RESULT_invalid_parameter    2u
#define SCS_RESULT_already_registered   3u
#define SCS_RESULT_not_found            4u
#define SCS_RESULT_unsupported_type     5u
#define SCS_RESULT_invalid_data         6u
#define SCS_RESULT_unknown              7u

/* ------------------------------------------------------------------------- */
/* Logging                                                                   */
/* ------------------------------------------------------------------------- */

typedef enum scs_log_type_t
{
    SCS_LOG_TYPE_message = 0,   /* Informational message. */
    SCS_LOG_TYPE_warning = 1,   /* Something looks wrong but we keep going. */
    SCS_LOG_TYPE_error   = 2    /* Something failed. */
} scs_log_type_t;

/*
 * Logging callback provided by the game.  The message is utf8 and must not be
 * retained - copy it if you need it after the call returns.
 */
typedef void (SCSAPI_CALL *scs_log_t)(const scs_log_type_t type, const scs_string_t message);

/* ------------------------------------------------------------------------- */
/* Version of the telemetry API                                              */
/* ------------------------------------------------------------------------- */

/* Version 1.00 - the one implemented by ETS2 1.3.0. */
#define SCS_TELEMETRY_VERSION_1_00 0u

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* SCSSDK_H */
