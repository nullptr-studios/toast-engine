#include "panel.hpp"

#include "../document_preprocess.hpp"
#include "../localization_apply.hpp"
#include "../ui_binds.hpp"
#include "../ui_system.hpp"

#include <RmlUi/Core/Context.h>
#include <RmlUi/Core/ElementDocument.h>
#include <toast/renderer/vulkan_renderer.hpp>

namespace toast {

Panel::Panel() {
	m_bind_store = std::make_unique<ui::UIBindStore>();
	m_element.onChangeCallback([this] { reloadDocument(); });
	m_color_scheme.onChangeCallback([this] { reloadDocument(); });
}

Panel::~Panel() {
	if (ui::UISystem::exists()) {
		ui::UISystem::get().cancelDeferredSetup(this);
	}
}

void Panel::updateInspectorMessages() {
	static const NodeMessage message {
	  .severity = NodeMessage::warning,
	  .id = 8,
	  .text = "Panel requires a UIElement",
	};

	if (m_element.hasValue()) {
		removeInspectorMessage(message);
	} else {
		addInspectorMessage(message);
	}
}

void Panel::onReflectedFieldChanged(std::string_view field_name) {
	if (!ui::UISystem::exists()) {
		return;
	}
	if (field_name == "m_fonts") {
		for (const auto& font : m_fonts) {
			ui::UISystem::get().loadFontFace(font);
		}
		reloadDocument();
	} else if (field_name == "m_localizations" || field_name == "m_image_localizations") {
		reloadDocument();
	}
}

void Panel::init() {
	ZoneScoped;

	if (!ui::UISystem::exists()) {
		return;
	}
	// World::loadNode and World::spawn init on a std::async worker
	if (!ui::UISystem::onUIThread()) {
		ui::UISystem::get().deferSetup(this, [this] { setup(); });
		return;
	}
	setup();
}

void Panel::begin() {
	if (ui::UISystem::exists()) {
		ui::UISystem::get().runDeferredSetup(this);
	}
}

void Panel::setup() {
	ZoneScoped;
	auto& ui = ui::UISystem::get();

	for (const auto& font : m_fonts) {
		ui.loadFontFace(font);
	}
	// Viewport-sized context
	glm::ivec2 dims {1920, 1080};
	if (renderer::VulkanRenderer::instance) {
		const auto extent = renderer::VulkanRenderer::instance->getOutputTarget().getExtent();
		if (extent.width > 0 && extent.height > 0) {
			dims = {static_cast<int>(extent.width), static_cast<int>(extent.height)};
		}
	}

	m_context = ui.createContext(name(), dims);
	if (!m_context) {
		return;
	}

	ui.registerContextOwner(m_context, this);
	loadDocument();
	ui.registerPanel(this);
}

void Panel::destroy() {
	if (!ui::UISystem::exists()) {
		return;
	}
	auto& ui = ui::UISystem::get();

	ui.cancelDeferredSetup(this);
	ui.unregisterPanel(this);
	unloadDocument();

	if (m_context) {
		ui.unregisterContextOwner(m_context);
		ui.destroyContext(m_context);
		m_context = nullptr;
	}
}

void Panel::onEnable() {
	if (m_document) {
		m_document->Show();
	}
}

void Panel::onDisable() {
	if (m_document) {
		m_document->Hide();
	}
}

void Panel::loadDocument() {
	ZoneScoped;

	if (!m_context) {
		return;
	}

	if (!m_element.hasValue()) {
		TOAST_WARN("UI", "Panel '{}' has no UI element assigned", name());
		return;
	}

	auto& ui = ui::UISystem::get();
	ui::UISystem::LocalizationScope scope;
	scope.color_scheme = m_color_scheme.hasValue() ? m_color_scheme.operator->() : nullptr;
	for (const auto& loc : m_localizations) {
		if (loc.hasValue()) {
			scope.texts.push_back(loc.operator->());
		}
	}
	for (const auto& loc : m_image_localizations) {
		if (loc.hasValue()) {
			scope.images.push_back(loc.operator->());
		}
	}
	ui.pushLocalizationScope(std::move(scope));

	ui::PreprocessContext preprocess_ctx;
	preprocess_ctx.inject_data_model = true;
	preprocess_ctx.style_uris = ui.globalStyleUris();
	preprocess_ctx.color_resolver = [&ui](std::string_view name) { return ui.colorHex(name); };
	preprocess_ctx.document_uri = std::string(m_element.path());
	preprocess_ctx.template_loader = &ui::UISystem::loadTemplateSource;

	const auto scan = ui::preprocessDocument(m_element->source(), preprocess_ctx);
	m_bind_store->reconcile(scan);

	if (!scan.events.empty() || !scan.binds.empty()) {
		m_binds = std::make_unique<ui::UIBinds>(m_context, this, scan, *m_bind_store);
	}

	// Localization scope must be active so TranslateString and localized images resolve
	m_document = m_context->LoadDocumentFromMemory(scan.transformed_rml, Rml::String(m_element.path()));
	if (m_document) {
		ui::applyImageLocalization(m_document);
	}
	ui.popLocalizationScope();

	if (!m_document) {
		TOAST_ERROR("UI", "Panel '{}' failed to load document '{}'", name(), m_element.path());
		return;
	}

	if (enabled()) {
		m_document->Show();
	}

	TOAST_TRACE("UI", "Panel '{}' loaded '{}'", name(), m_element.path());
}

void Panel::unloadDocument() {
	if (m_context && m_document) {
		m_context->UnloadDocument(m_document);
		m_document = nullptr;
	}
	// Drop only after the document is gone
	m_binds.reset();
}

void Panel::reloadDocument() {
	unloadDocument();
	loadDocument();
}

auto Panel::elementClientSize(const std::string& id) -> glm::vec2 {
	auto* element = m_document ? m_document->GetElementById(id) : nullptr;
	return element ? glm::vec2(element->GetClientWidth(), element->GetClientHeight()) : glm::vec2(0.0f);
}

}
