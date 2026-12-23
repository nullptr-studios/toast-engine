@page manual The manual

The manual explains each engine system: what it's for and how you use it from an extension. It also says where it bites. It's
written in roughly the order you'll need things, so reading it top to bottom works, but every page stands on its
own. The tutorials build things. These pages explain what the tutorials are standing on, and when you want every
overload and every thread rule, they link into the API reference.

## How the engine runs

Start with @subpage manual_application, which covers who starts the engine and what happens in one frame. Next is
@subpage manual_extensions, about the `.toast` manifest and how extensions get built and hot-reloaded.

Extensions talk to each other in a few ways. An extension finds another's code at runtime through
@subpage manual_services, without linking against it. Broadcasts that anyone can send go through
@subpage manual_events, which also covers `defer` and the events the editor can see. Per-node callbacks that you
wire in code or in the editor are @subpage manual_signals.

## The world

Read @subpage manual_nodes first. When you're not sure
what shape a feature should take, @subpage manual_node_choice helps you choose what to
build. Coming from another engine? @subpage manual_node_models compares nodes with ECS and actors, and is
honest about where Toast Engine is worse.

The deeper material starts with @subpage manual_world, about the owners that hold node trees. Scene loading and swapping
are there too. Five pages hang off it:

| Page | Read it for |
|---|---|
| @ref manual_node3d | Z up and Y forward, local versus world transforms, when they sync |
| @ref manual_math | glm in C++ and every Lua vector and quaternion function |
| @ref manual_prefabs | The `.tnode` formats, instancing and overrides, node types that failed to load |
| @ref manual_boxes | What a Box is and why it outlives its node |
| @ref manual_picking | Clicking on things, and Volume |

How nodes tick in parallel, and what the tree locks protect, is in @subpage manual_ticking. The attributes you put on fields and
what the generator does with them are in @subpage manual_reflection.

## Runtime services

Delta time and the fixed-step accumulator live in @subpage manual_time, along with the thread pool. What runs on
which thread, and how to keep gameplay code safe when it does, is @subpage manual_threading. Logs and Tracy are in
@subpage manual_logging, and when you need to know where the memory went or why a frame took 40 ms, read
@subpage manual_memory. The SDL window is @subpage manual_window, including what happens when
there isn't one (in the editor there isn't). For tools and debugging there's @subpage manual_debug_draw, and the handles you drag in the viewport are
@subpage manual_gizmos. The small executable that runs a project or a shipped game gets @subpage manual_player.

## Data

Every path in Toast Engine is a URI, and every node and asset has a UID: both are in @subpage manual_uri. Every file the
engine loads goes through @subpage manual_assets. Your own data
formats are in @subpage manual_data_schemas. Every tweakable value, from `time.scale` to an extension's own options, is
a parameter, explained in @subpage manual_settings. Last comes @subpage manual_console. Press F12.

## Official extensions

Reading a gamepad or playing a sound isn't in the engine core. We maintain extensions for that, and
@subpage manual_official_extensions has a page on each.
