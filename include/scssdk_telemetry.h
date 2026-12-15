/*
 * scssdk_telemetry.h
 *
 * Telemetry API of the SCS Telemetry SDK v1.0 (used by ETS2 1.3.0, win_x86).
 *
 * A telemetry plugin is an ordinary 32 bit DLL exporting:
 *
 *   SCSAPI_RESULT scs_telemetry_init(const scs_u32_t version,
 *                                    const scs_telemetry_init_params_t *const params);
 *   SCSAPI_VOID   scs_telemetry_shutdown(void);
 *
 * The game resolves both symbols by name with GetProcAddress().
 *
 * LAYOUT NOTE
 * -----------
 * SDK v1.0 passes the logging callback and the game identification directly in
 * the init parameter block ("flat" layout).  Later SDK revisions (1.4+) wrapped
 * them into a nested "common" member and renamed the struct.  ETS2 1.3.0 uses
 * the flat v1.0 layout, which is the default here.  If you need to build against
 * a newer SDK, define SCS_TELEMETRY_USE_COMMON_LAYOUT before including this
 * header to get the nested layout instead.
 */

#ifndef SCSSDK_TELEMETRY_H
#define SCSSDK_TELEMETRY_H

#include "scssdk.h"
#include "scssdk_value.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------------- */
/* Channels                                                                  */
/* ------------------------------------------------------------------------- */

typedef enum scs_telemetry_channel_flags_t
{
    /* No special behaviour. */
    SCS_TELEMETRY_CHANNEL_FLAG_none = 0x00000000u,

    /*
     * The callback is invoked once with a value of type
     * SCS_VALUE_TYPE_invalid as soon as the callback is registered.
     */
    SCS_TELEMETRY_CHANNEL_FLAG_no_value = 0x00000001u
} scs_telemetry_channel_flags_t;

typedef enum scs_telemetry_init_result_t
{
    SCS_TELEMETRY_INIT_RESULT_ok        = SCS_RESULT_ok,
    SCS_TELEMETRY_INIT_RESULT_unsupported = SCS_RESULT_unsupported
} scs_telemetry_init_result_t;

typedef enum scs_telemetry_shutdown_reason_t
{
    SCS_TELEMETRY_SHUTDOWN_REASON_game_shutdown = 0,
    SCS_TELEMETRY_SHUTDOWN_REASON_plugin_unload = 1
} scs_telemetry_shutdown_reason_t;

/*
 * Callback invoked by the game whenever the value of a registered channel
 * changes.  The value pointer is only valid inside the callback.
 */
typedef void (SCSAPI_CALL *scs_telemetry_callback_t)(const scs_string_t     name,
                                                     const scs_u32_t        index,
                                                     const scs_value_t     *const value,
                                                     const scs_context_t    context);

/* ------------------------------------------------------------------------- */
/* Init parameters                                                           */
/* ------------------------------------------------------------------------- */

#if defined(SCS_TELEMETRY_USE_COMMON_LAYOUT)

/*
 * Layout used by SDK 1.4 and newer.  Kept for reference / forward porting.
 */
typedef struct scs_sdk_init_params_v100_t
{
    const scs_string_t game_name;
    const scs_string_t game_version;
    const scs_log_t    log;
} scs_sdk_init_params_v100_t;

typedef struct scs_telemetry_init_params_t
{
    scs_sdk_init_params_v100_t common;

    SCSAPI_RESULT (SCSAPI_CALL *register_for_channel)(const scs_string_t  name,
                                                      const scs_u32_t     index,
                                                      const scs_u32_t     flags,
                                                      const scs_telemetry_callback_t callback,
                                                      const scs_context_t context);

    SCSAPI_VOID (SCSAPI_CALL *unregister_from_channel)(const scs_string_t name,
                                                       const scs_u32_t    index);
} scs_telemetry_init_params_t;

#else /* !SCS_TELEMETRY_USE_COMMON_LAYOUT */

/*
 * SDK v1.0 "flat" layout - what ETS2 1.3.0 hands to the plugin.
 */
typedef struct scs_telemetry_init_params_t
{
    const scs_string_t game_name;
    const scs_string_t game_version;
    const scs_log_t    log;

    SCSAPI_RESULT (SCSAPI_CALL *register_for_channel)(const scs_string_t  name,
                                                      const scs_u32_t     index,
                                                      const scs_u32_t     flags,
                                                      const scs_telemetry_callback_t callback,
                                                      const scs_context_t context);

    SCSAPI_VOID (SCSAPI_CALL *unregister_from_channel)(const scs_string_t name,
                                                       const scs_u32_t    index);
} scs_telemetry_init_params_t;

#endif /* SCS_TELEMETRY_USE_COMMON_LAYOUT */

/* ------------------------------------------------------------------------- */
/* Well known channel names (SDK v1.0)                                       */
/* ------------------------------------------------------------------------- */

#define SCS_TELEMETRY_CHANNEL_game_time            "game.time"
#define SCS_TELEMETRY_CHANNEL_game_paused          "game.paused"
#define SCS_TELEMETRY_CHANNEL_game_realtime        "game.realtime"

#define SCS_TELEMETRY_CHANNEL_truck_speed          "truck.speed"
#define SCS_TELEMETRY_CHANNEL_truck_engine_rpm     "truck.engine.rpm"
#define SCS_TELEMETRY_CHANNEL_truck_engine_on      "truck.engine.enabled"
#define SCS_TELEMETRY_CHANNEL_truck_fuel_amount    "truck.fuel.amount"

#define SCS_TELEMETRY_CHANNEL_trailer_attached     "trailer.attached"

#define SCS_TELEMETRY_CHANNEL_world_placement      "world.placement"
#define SCS_TELEMETRY_CHANNEL_world_speed          "world.speed"

/* ------------------------------------------------------------------------- */
/* Exported plugin entry points                                              */
/* ------------------------------------------------------------------------- */

typedef SCSAPI_RESULT (SCSAPI_CALL *scs_telemetry_init_t)(const scs_u32_t version,
                                                          const scs_telemetry_init_params_t *const params);

typedef SCSAPI_VOID (SCSAPI_CALL *scs_telemetry_shutdown_t)(void);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* SCSSDK_TELEMETRY_H */
