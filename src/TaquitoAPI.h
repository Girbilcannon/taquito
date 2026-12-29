#pragma once

#define TAQUITO_VERSION "1.0.2.21"
#define EV_TAQUITO_PATHING_STATE "EV_TAQUITO_PATHING_STATE"
#define EV_TAQUITO_PATHING_REQUEST "EV_TAQUITO_PATHING_REQUEST"

// STATE: void* -> NUL-terminated UTF-8 JSON, schema 1. Copy during the
// synchronous Events_Raise callback; never retain the payload pointer.
// REQUEST: nullptr. Replies retain the revision unless content has changed.
// Optional scale.minimap/worldMap.icons/trails fields are numeric user multipliers.
// mapVisibility.minimap/worldMap are the saved map checkbox values (JSON booleans).
// The in-world display switch stays private. Map ownership/routing is not exported.
// Sharing is automatic while Pie UI is loaded/ready; requests during changes
// receive the next complete snapshot on the UI thread. active=false signals unloading; consumers
// clear Taquito output. See PIEUI_PATHING_STATE_API.md.

// RANGE_PREVIEW_STATE: optional schema-1 companion event, same payload lifetime
// and PATHING_REQUEST replay. Coordinates and resolved radii are Mumble metres.
// See PIEUI_RANGE_PREVIEW_API.md. This is visual state; Taquito owns activation.
#define EV_TAQUITO_RANGE_PREVIEW_STATE "EV_TAQUITO_RANGE_PREVIEW_STATE"
