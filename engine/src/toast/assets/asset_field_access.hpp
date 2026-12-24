/**
 * @file asset_field_access.hpp
 * @author Xein
 * @date 27 Nov 2026
 * @api TOAST_API
 * @brief Reflection getters and setters for `Handle<T>` fields: they read and write UIDs, not handles
 * @ingroup api_assets
 *
 * The reflection generator picks these for any `[[Reflect]]` field whose type is an asset handle (or
 * a vector of them), so prefabs, the inspector and Lua all see the field as a UID and loading
 * happens on assignment. You don't use them directly.
 *
 * @see @ref manual_reflection
 */

#pragma once

#include <any>
#include <toast/assets/assets.hpp>
#include <toast/reflect/reflect.hpp>
#include <toast/uid.hpp>
#include <vector>

namespace toast {

/**
 * @brief Field accessor for a single `Handle<T>` member
 *
 * @tparam Class   The reflected class that owns the field
 * @tparam Handle  The field's handle type; its `asset_type` says what to load
 * @tparam Tag     Generated tag type that names the member pointer through `_detail::Accessor`
 */
template<class Class, typename Handle, typename Tag>
struct AssetFieldAccess {
	/**
	 * @brief Returns the field's UID (0 if unset), wrapped in `std::any`
	 * @param obj  Pointer to a @p Class
	 * @return `std::any` holding a toast::UID
	 */
	static auto get(void* obj) -> std::any {
		return std::any {(static_cast<Class*>(obj)->*_detail::template Accessor<Tag>::member).uid()};
	}

	/**
	 * @brief Loads the asset with the given UID and assigns the handle
	 *
	 * Loading goes through assets::load(), so it blocks on the asset manager. Anything other than a
	 * toast::UID in @p value is ignored.
	 *
	 * @param obj    Pointer to a @p Class
	 * @param value  `std::any` holding a toast::UID
	 */
	static void set(void* obj, std::any value) {
		if (auto* uid = std::any_cast<toast::UID>(&value)) {
			auto& member = static_cast<Class*>(obj)->*_detail::template Accessor<Tag>::member;
			// UID 0 means "no asset" (a script assigning nil, a cleared slot): empty, without a load attempt
			member = uid->data() == 0 ? Handle {} : assets::load<typename Handle::asset_type>(*uid);
		}
	}
};

/**
 * @brief Field accessor for a `std::vector<Handle<T>>` member; the reflected value is `std::vector<toast::UID>`
 *
 * @tparam Class   The reflected class that owns the field
 * @tparam Vector  The field's vector type
 * @tparam Tag     Generated tag type naming the member pointer
 */
template<class Class, typename Vector, typename Tag>
struct AssetArrayFieldAccess {
	using Handle = typename Vector::value_type;       ///< Element handle type
	using AssetType = typename Handle::asset_type;    ///< What each element loads

	                                                  /**
																										 * @brief Returns the UIDs of every element, empty handles as 0
																										 * @param obj  Pointer to a @p Class
																										 * @return `std::any` holding `std::vector<toast::UID>`
																										 */
	static auto get(void* obj) -> std::any {
		const Vector& handles = static_cast<Class*>(obj)->*_detail::template Accessor<Tag>::member;
		std::vector<toast::UID> uids;
		uids.reserve(handles.size());
		for (const auto& handle : handles) {
			uids.push_back(handle.uid());
		}
		return std::any {std::move(uids)};
	}

	/**
	 * @brief Loads every UID and replaces the whole vector, missing assets become empty handles that keep their UID
	 * @param obj    Pointer to a @p Class
	 * @param value  `std::any` holding `std::vector<toast::UID>`; anything else is ignored
	 */
	static void set(void* obj, std::any value) {
		if (auto* uids = std::any_cast<std::vector<toast::UID>>(&value)) {
			Vector handles;
			handles.reserve(uids->size());
			for (toast::UID uid : *uids) {
				handles.push_back(assets::load<AssetType>(uid));
			}
			static_cast<Class*>(obj)->*_detail::template Accessor<Tag>::member = std::move(handles);
		}
	}
};

}
