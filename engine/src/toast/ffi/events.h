/**
 * @file events.h
 * @author Xein
 * @date 15 Jun 2026
 * @brief C access to engine events, carried as serialized protobuf messages
 *
 * Only events registered with `TOAST_PROTO_EVENT` are reachable from here,
 * and they're named by their protobuf type name, for example
 * `"proto.events.WindowResize"`. The editor uses this to listen to engine
 * events from C#.
 *
 * Delivery happens on the engine's tick thread during toast_tick(), never on
 * the thread that called events_send().
 *
 * @ingroup api_ffi
 * @see @ref manual_events, @ref arch_ffi
 */

#pragma once
#include "export.h"

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Receives one event
 * @param name       Protobuf type name of the event
 * @param data       Serialized message; valid only during the call
 * @param size       Byte count of @p data
 * @param user_data  The pointer given to events_listener_subscribe()
 * @return Nonzero to mark the event handled, which stops lower-priority listeners from seeing it
 */
typedef int (*event_callback)(const char* name, const uint8_t* data, uint32_t size, void* user_data) NOEXCEPT;

/**
 * @brief Creates a listener that subscriptions hang off
 * @return A handle, never 0
 * @threadsafe
 */
TOAST_C_API uint32_t events_listener_create(void) NOEXCEPT;
/**
 * @brief Destroys a listener and drops all of its subscriptions
 * @param handle  From events_listener_create()
 */
TOAST_C_API void events_listener_destroy(uint32_t handle) NOEXCEPT;
/**
 * @brief Subscribes @p callback to the event named @p name
 * @param handle     Listener handle
 * @param name       Protobuf type name; see events_name()
 * @param callback   Called on the tick thread for each matching event
 * @param user_data  Passed back to @p callback
 * @param priority   Higher runs earlier
 * @return 0 on success, -1 for an unknown listener or event, or a null name or callback
 */
TOAST_C_API int events_listener_subscribe(
    uint32_t handle, const char* name, event_callback callback, void* user_data, signed char priority
) NOEXCEPT;
/**
 * @brief Removes the listener's subscription to @p name, unknown names are ignored
 * @param handle  Listener handle
 * @param name    Protobuf type name
 */
TOAST_C_API void events_listener_unsubscribe(uint32_t handle, const char* name) NOEXCEPT;
/**
 * @brief Deserializes @p data and queues it as the C++ event named @p name
 * @param name  Protobuf type name
 * @param data  Serialized message
 * @param size  Byte count
 * @return Negative for an unknown name; otherwise whatever the event's send hook returns
 * @threadsafe
 */
TOAST_C_API int events_send(const char* name, const uint8_t* data, uint32_t size) NOEXCEPT;
/**
 * @brief Returns how many events are reachable from C
 * @return Count of registered protobuf events, it changes when extensions load or unload
 */
TOAST_C_API uint32_t events_count(void) NOEXCEPT;
/**
 * @brief Returns the name of event @p index, sorted alphabetically
 * @param index  0 to events_count() - 1
 * @return The name, or null out of range, valid until the next extension load or unload
 */
TOAST_C_API const char* events_name(uint32_t index) NOEXCEPT;

#ifdef __cplusplus
}
#endif
