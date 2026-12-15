/*
 * scssdk_value.h
 *
 * Value container used by the SCS telemetry callbacks (SDK v1.0 / ETS2 1.3.0).
 *
 * Layout matches the official SDK: a type tag followed by a union.  All members
 * are naturally aligned for win_x86, so the struct is 4 byte aligned in every
 * case except the 64 bit / double based members which are 8 byte aligned.
 */

#ifndef SCSSDK_VALUE_H
#define SCSSDK_VALUE_H

#include "scssdk.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum scs_value_type_t
{
    SCS_VALUE_TYPE_invalid = 0,
    SCS_VALUE_TYPE_bool,
    SCS_VALUE_TYPE_s32,
    SCS_VALUE_TYPE_u32,
    SCS_VALUE_TYPE_u64,
    SCS_VALUE_TYPE_float,
    SCS_VALUE_TYPE_double,
    SCS_VALUE_TYPE_fvector,
    SCS_VALUE_TYPE_dvector,
    SCS_VALUE_TYPE_euler,
    SCS_VALUE_TYPE_fplacement,
    SCS_VALUE_TYPE_dplacement,
    SCS_VALUE_TYPE_string
} scs_value_type_t;

typedef struct scs_value_bool_t
{
    scs_u8_t value; /* 0 or 1 */
} scs_value_bool_t;

typedef struct scs_value_s32_t
{
    scs_s32_t value;
} scs_value_s32_t;

typedef struct scs_value_u32_t
{
    scs_u32_t value;
} scs_value_u32_t;

typedef struct scs_value_u64_t
{
    scs_u64_t value;
} scs_value_u64_t;

typedef struct scs_value_float_t
{
    scs_float_t value;
} scs_value_float_t;

typedef struct scs_value_double_t
{
    scs_double_t value;
} scs_value_double_t;

typedef struct scs_value_fvector_t
{
    scs_float_t x;
    scs_float_t y;
    scs_float_t z;
} scs_value_fvector_t;

typedef struct scs_value_dvector_t
{
    scs_double_t x;
    scs_double_t y;
    scs_double_t z;
} scs_value_dvector_t;

typedef struct scs_value_euler_t
{
    scs_float_t heading;
    scs_float_t pitch;
    scs_float_t roll;
} scs_value_euler_t;

typedef struct scs_value_fplacement_t
{
    scs_value_fvector_t position;
    scs_value_euler_t  orientation;
} scs_value_fplacement_t;

typedef struct scs_value_dplacement_t
{
    scs_value_dvector_t position;
    scs_value_euler_t   orientation;
} scs_value_dplacement_t;

typedef struct scs_value_t
{
    scs_value_type_t type;
    union
    {
        scs_value_bool_t       value_bool;
        scs_value_s32_t        value_s32;
        scs_value_u32_t        value_u32;
        scs_value_u64_t        value_u64;
        scs_value_float_t      value_float;
        scs_value_double_t     value_double;
        scs_value_fvector_t    value_fvector;
        scs_value_dvector_t    value_dvector;
        scs_value_euler_t      value_euler;
        scs_value_fplacement_t value_fplacement;
        scs_value_dplacement_t value_dplacement;
        scs_string_t           value_string;
    };
} scs_value_t;

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* SCSSDK_VALUE_H */
