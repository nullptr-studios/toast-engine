-- ============================================================
-- AUTO-GENERATED FILE - DO NOT MODIFY DIRECTLY
-- Changes will not persist
-- ============================================================

---@class EventDescriptor<T>
---@field name string

---@class EventListener
local EventListener = {}
---@generic T
---@param descriptor EventDescriptor<T>
---@param callback string|fun(event: T): boolean?
function EventListener:subscribe(descriptor, callback) end
---@generic T
---@param descriptor EventDescriptor<T>
---@param method_name string?
function EventListener:unsubscribe(descriptor, method_name) end

---@class eventlib
event = {}
---@generic T
---@param descriptor EventDescriptor<T>
---@param payload T
function event.send(descriptor, payload) end

---@alias UID string

---@class PhysicsBodyShape
---@field node Node?
---@field body integer
---@field shape integer

---@class BroadPhasePair
---@field a PhysicsBodyShape
---@field b PhysicsBodyShape

---@class ContactPoint
---@field position vec3
---@field penetration number

---@class ContactEventData
---@field pair BroadPhasePair
---@field normal vec3
---@field contacts ContactPoint[]

---@class EventsTable
---@field AssetReloaded EventDescriptor<AssetReloaded>
---@field AssetReplaced EventDescriptor<AssetReplaced>
---@field AttachNode EventDescriptor<AttachNode>
---@field CacheNode EventDescriptor<CacheNode>
---@field ClearEditorSignalConnections EventDescriptor<ClearEditorSignalConnections>
---@field ClearUnusedAssets EventDescriptor<ClearUnusedAssets>
---@field DebugOverlayCapture EventDescriptor<DebugOverlayCapture>
---@field DebugOverlayCursor EventDescriptor<DebugOverlayCursor>
---@field DestroyNode EventDescriptor<DestroyNode>
---@field ExitApplication EventDescriptor<ExitApplication>
---@field ExtensionReloadProgress EventDescriptor<ExtensionReloadProgress>
---@field ExtensionUpdateAvailable EventDescriptor<ExtensionUpdateAvailable>
---@field ExtensionsChanged EventDescriptor<ExtensionsChanged>
---@field HierarchyChanged EventDescriptor<HierarchyChanged>
---@field LoadNode EventDescriptor<LoadNode>
---@field LoadNodeByURI EventDescriptor<LoadNodeByURI>
---@field MakeNodeGlobal EventDescriptor<MakeNodeGlobal>
---@field PrefabAssetReloaded EventDescriptor<PrefabAssetReloaded>
---@field PreviewAsset EventDescriptor<PreviewAsset>
---@field ReloadAssetsManifest EventDescriptor<ReloadAssetsManifest>
---@field RemoveSignalConnection EventDescriptor<RemoveSignalConnection>
---@field RequestSignalCallables EventDescriptor<RequestSignalCallables>
---@field RequestSignalState EventDescriptor<RequestSignalState>
---@field SceneChanged EventDescriptor<SceneChanged>
---@field ScriptAssetReloaded EventDescriptor<ScriptAssetReloaded>
---@field SetWorldRoot EventDescriptor<SetWorldRoot>
---@field StartupProgress EventDescriptor<StartupProgress>
---@field WindowChar EventDescriptor<WindowChar>
---@field WindowClose EventDescriptor<WindowClose>
---@field WindowDisplayScale EventDescriptor<WindowDisplayScale>
---@field WindowDrop EventDescriptor<WindowDrop>
---@field WindowFocus EventDescriptor<WindowFocus>
---@field WindowHdr EventDescriptor<WindowHdr>
---@field WindowKey EventDescriptor<WindowKey>
---@field WindowMouseButton EventDescriptor<WindowMouseButton>
---@field WindowMouseLock EventDescriptor<WindowMouseLock>
---@field WindowMousePosition EventDescriptor<WindowMousePosition>
---@field WindowMouseScroll EventDescriptor<WindowMouseScroll>
---@field WindowResize EventDescriptor<WindowResize>
Events = {}

---@class AssetReloaded
---@field uid UID
---@field type string
---@field replaced boolean

---@class AssetReplaced
---@field uid UID
---@field type string

---@class AttachNode
---@field node Node
---@field parent Node

---@class CacheNode
---@field node Node

---@class ClearEditorSignalConnections
---@field source_node UID
---@field declaring_type string
---@field signal string

---@class ClearUnusedAssets

---@class DebugOverlayCapture
---@field mouse boolean
---@field keyboard boolean

---@class DebugOverlayCursor
---@field owned boolean

---@class DestroyNode
---@field node Node

---@class ExitApplication

---@class ExtensionReloadProgress
---@field extension string
---@field stage integer
---@field fraction number
---@field message string

---@class ExtensionUpdateAvailable
---@field id string
---@field name string
---@field current string
---@field latest string
---@field version string

---@class ExtensionsChanged

---@class HierarchyChanged

---@class LoadNode
---@field uid UID

---@class LoadNodeByURI
---@field uri string

---@class MakeNodeGlobal
---@field node Node

---@class PrefabAssetReloaded
---@field uid UID

---@class PreviewAsset
---@field uid string
---@field content string

---@class ReloadAssetsManifest

---@class RemoveSignalConnection
---@field source_node UID
---@field declaring_type string
---@field signal string
---@field target_node UID
---@field function string

---@class RequestSignalCallables
---@field request integer
---@field source_node UID
---@field declaring_type string
---@field signal string
---@field target_node UID

---@class RequestSignalState
---@field node UID

---@class SceneChanged

---@class ScriptAssetReloaded
---@field uid UID

---@class SetWorldRoot
---@field node Node

---@class StartupProgress
---@field title string
---@field finished integer
---@field total integer
---@field active string[]
---@field ended boolean

---@class WindowChar
---@field key integer

---@class WindowClose
---@field window_id integer

---@class WindowDisplayScale
---@field scale number

---@class WindowDrop
---@field files string[]

---@class WindowFocus
---@field focused boolean

---@class WindowHdr
---@field enabled boolean
---@field sdr_white number
---@field headroom number

---@class WindowKey
---@field key integer
---@field scancode integer
---@field action integer
---@field mods integer

---@class WindowMouseButton
---@field button integer
---@field action integer
---@field mods integer

---@class WindowMouseLock
---@field locked boolean

---@class WindowMousePosition
---@field x number
---@field y number

---@class WindowMouseScroll
---@field x number
---@field y number

---@class WindowResize
---@field width integer
---@field height integer

