@page editor_official_extensions Official extensions

Some of the extensions we maintain bring a panel of their own. They open in the
drawer and are in the **Tools** menu, and those with assets also open when you
double-click one.

@image html ext_editor_tools.svg "The Curve Editor (1) and the Haptics Editor (2) in the Tools menu. Palette Editor and Table Editor come from other extensions"

| Panel | Comes with | Edits |
|---|---|---|
| @subpage editor_ext_curves | toast-curves | `.tcurve` files |
| @subpage editor_ext_input | toast-input | `.thaptic` files |
| @subpage editor_ext_discord | toast-discord | Nothing on disk, it tries presence and sign-in |
| @subpage editor_ext_steamworks | toast-steamworks | Nothing on disk, it shows and changes what Steam has for your account |

toast-input's actions and layouts open in the regular Data editor
(@ref editor_manual_tools). toast-fmod has no panel: its assets come from FMOD Studio,
and its nodes are set up in the Inspector. toast-crash opens a window only when
something crashes, which @ref manual_ext_crash describes.

To write a panel like these, see @ref editor_manual_extensions.
