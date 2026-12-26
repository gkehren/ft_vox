#include <Engine/PlayerUiComponents.hpp>
#include <Renderer/MinecraftTextures.hpp>

#include <array>
#include <cmath>
#include <cstdio>

namespace gameui
{
namespace
{
Clip lineBelow(Clip rect, float height)
{
	return {{rect.rect.x, rect.rect.y, rect.rect.z, std::min(rect.rect.w, rect.rect.y + height)}};
}

float blockTintFlags(TextureType type, TextureType topFace)
{
	int flags = 0;
	if (topFace == GRASS_TOP || blockUsesGrassTint(type))
		flags |= 1;
	if (blockIsFoliage(type))
		flags |= 2;
	if (blockLayerIsTransparent(type))
		flags |= 4;
	return static_cast<float>(flags);
}
} // namespace

// --- Slot contract ---------------------------------------------------------

SlotGrid slotGrid(Clip bounds, int columns, int rows, float gap)
{
	columns = std::max(1, columns);
	rows = std::max(1, rows);
	gap = std::max(0.f, gap);
	const glm::vec2 extent = size(bounds);
	const float cell = std::min((extent.x - gap * float(columns - 1)) / float(columns),
								(extent.y - gap * float(rows - 1)) / float(rows));
	return {bounds, columns, rows, std::max(0.f, cell), gap};
}

float centeredSlotSize(Clip bounds, int count, float gap, float maxCell)
{
	count = std::max(1, count);
	gap = std::max(0.f, gap);
	const float fit = (size(bounds).x - gap * float(count - 1)) / float(count);
	const float limit = maxCell > 0.f ? std::min(fit, maxCell) : fit;
	return std::max(0.f, limit);
}

Clip slotCell(const SlotGrid &grid, int column, int row)
{
	if (column < 0 || row < 0 || column >= grid.columns || row >= grid.rows)
		return {};
	const glm::vec2 origin = glm::vec2(grid.bounds.rect) +
		glm::vec2(float(column), float(row)) * (grid.cell + grid.gap);
	return rectangle(origin, {grid.cell, grid.cell});
}

int slotIndexAt(const SlotGrid &grid, glm::vec2 point)
{
	if (grid.cell <= 0.f || grid.columns < 1 || grid.rows < 1 ||
	    !std::isfinite(point.x) || !std::isfinite(point.y))
		return -1;
	const glm::vec2 local = point - glm::vec2(grid.bounds.rect);
	const float pitch = grid.cell + grid.gap;
	if (pitch <= 0.f || !std::isfinite(local.x) || !std::isfinite(local.y) ||
	    local.x < 0.f || local.y < 0.f ||
	    local.x >= pitch * static_cast<float>(grid.columns) ||
	    local.y >= pitch * static_cast<float>(grid.rows))
		return -1;
	const int column = int(std::floor(local.x / pitch));
	const int row = int(std::floor(local.y / pitch));
	if (column < 0 || row < 0 || column >= grid.columns || row >= grid.rows)
		return -1;
	// Reject the gap between cells so a press in the gutter hits nothing.
	if (!hit(slotCell(grid, column, row), point))
		return -1;
	return row * grid.columns + column;
}

Clip centeredSlotStrip(Clip bounds, int count, float cell, float gap)
{
	count = std::max(1, count);
	const float width = float(count) * cell + float(count - 1) * std::max(0.f, gap);
	const glm::vec2 origin{bounds.rect.x + (size(bounds).x - width) * 0.5f,
		bounds.rect.y + size(bounds).y - cell};
	return rectangle(origin, {std::max(0.f, width), cell});
}

int centeredSlotIndexAt(Clip bounds, int count, float cell, float gap, glm::vec2 point)
{
	const auto strip = centeredSlotStrip(bounds, count, cell, gap);
	return slotIndexAt(slotGrid(strip, count, 1, gap), point);
}

std::string_view formatCount(uint32_t count, char (&buffer)[8])
{
	if (count <= 1)
		return {};
	if (count > 99)
	{
		std::snprintf(buffer, sizeof(buffer), "99+");
		return buffer;
	}
	std::snprintf(buffer, sizeof(buffer), "%u", count);
	return buffer;
}

// --- Tooltip ---------------------------------------------------------------

TooltipLayout tooltipLayout(Clip bounds, glm::vec2 pointer, glm::vec2 extent, float gap)
{
	const glm::vec2 available = size(bounds);
	const glm::vec2 box = glm::min(glm::max(extent, glm::vec2(0.f)), available);
	if (available.x <= 0.f || available.y <= 0.f)
		return {{}, false};
	float x = pointer.x + gap;
	if (x + box.x > bounds.rect.z)
		x = pointer.x - gap - box.x;
	float y = pointer.y - gap - box.y;
	bool below = false;
	if (y < bounds.rect.y)
	{
		y = pointer.y + gap;
		below = true;
	}
	x = std::clamp(x, bounds.rect.x, std::max(bounds.rect.x, bounds.rect.z - box.x));
	y = std::clamp(y, bounds.rect.y, std::max(bounds.rect.y, bounds.rect.w - box.y));
	return {rectangle({x, y}, box), below};
}

glm::vec2 tooltipExtent(FontView font, std::string_view text, const style::Theme &theme, float scale,
						float fontScale)
{
	const float s = scale > 0.f ? scale : 1.f;
	const float glyphs = fontScale > 0.f ? fontScale : 1.f;
	const float width = font.measure(text, style::typeScale(style::TextRole::Caption) * s * glyphs) +
		2.f * theme.space.sm * s;
	return {width, style::lineHeight(style::TextRole::Caption) * s + 2.f * theme.space.xs * s};
}

// --- Toasts ----------------------------------------------------------------

namespace
{
/// Bound a toast field without splitting a UTF-8 sequence.
std::string boundedText(std::string_view text)
{
	if (text.size() <= Toast::kMaxText)
		return std::string(text);
	size_t size = Toast::kMaxText;
	while (size && (static_cast<unsigned char>(text[size]) & 0xc0) == 0x80)
		--size;
	return std::string(text.substr(0, size));
}
} // namespace

bool ToastQueue::push(Toast toast)
{
	toast.title = boundedText(toast.title);
	toast.body = boundedText(toast.body);
	const bool full = m_count == kCapacity;
	const size_t keep = std::min(m_count, kCapacity - 1);
	for (size_t i = keep; i > 0; --i)
		m_toasts[i] = m_toasts[i - 1];
	m_toasts[0] = toast;
	m_toasts[0].age = 0.f;
	m_count = std::min(m_count + 1, size_t(kCapacity));
	return !full;
}

void ToastQueue::advance(float dt)
{
	if (!(dt > 0.f))
		return;
	// R08: age in place. Nothing is copied or moved while no entry expires, and
	// an expiring entry is compacted with moves only (never a self-move).
	size_t write = 0;
	for (size_t read = 0; read < m_count; ++read)
	{
		Toast &entry = m_toasts[read];
		entry.age += dt;
		if (entry.lifetime > 0.f && entry.age >= entry.lifetime)
			continue;
		if (write != read)
			m_toasts[write] = std::move(entry);
		++write;
	}
	// Release the retired slots so their text does not outlive the notification.
	for (size_t index = write; index < m_count; ++index)
		m_toasts[index] = {};
	m_count = write;
}

void ToastQueue::clear()
{
	m_toasts.fill({});
	m_count = 0;
}

bool ToastQueue::dismiss(uint32_t id)
{
	size_t write = 0;
	bool removed = false;
	for (size_t read = 0; read < m_count; ++read)
	{
		if (m_toasts[read].id == id)
		{
			removed = true;
			continue;
		}
		if (write != read)
			m_toasts[write] = std::move(m_toasts[read]);
		++write;
	}
	if (removed)
	{
		for (size_t index = write; index < m_count; ++index)
			m_toasts[index] = {};
		m_count = write;
	}
	return removed;
}

// --- Confirmation ----------------------------------------------------------

ConfirmationLayout confirmationLayout(Clip bounds, glm::vec2 preferred, bool destructive,
									  const style::Theme &theme, float scale)
{
	(void)destructive; // geometry is identical; only the default focus differs
	const float s = scale > 0.f ? scale : 1.f;
	const auto panel = anchor(bounds, preferred, {0.5f, 0.5f});
	ConfirmationLayout layout{};
	layout.panel = panel;
	const auto body = inset(panel, theme.space.xl * s);
	const float titleHeight = style::lineHeight(style::TextRole::Heading) * s;
	const float buttonHeight = theme.size.buttonHeight * s;
	const float gap = theme.space.md * s;
	layout.title = lineBelow(body, titleHeight);
	layout.confirm = {{body.rect.z - (size(body).x - gap) * 0.5f, body.rect.w - buttonHeight,
		body.rect.z, body.rect.w}};
	layout.cancel = {{body.rect.x, body.rect.w - buttonHeight,
		layout.confirm.rect.x - gap, body.rect.w}};
	layout.body = {{body.rect.x, layout.title.rect.w + theme.space.md * s, body.rect.z,
		layout.cancel.rect.y - theme.space.md * s}};
	return layout;
}

// --- Progress --------------------------------------------------------------

Clip progressFill(Clip track, float value)
{
	return {{track.rect.x, track.rect.y, track.rect.x + size(track).x * progressFraction(value), track.rect.w}};
}

// --- Surface ---------------------------------------------------------------

void Surface::fill(Clip rect, glm::vec4 color, float radius) const
{
	if (color.a <= 0.f || rect.empty())
		return;
	const float r = std::min({std::max(0.f, radius), size(rect).x * 0.5f, size(rect).y * 0.5f});
	if (r < 0.5f)
	{
		m_out.panel(rect.rect, color, m_clip);
		return;
	}
	m_out.box(rect.rect, color, color, {}, r, 0.f, 0.f, m_clip);
}

void Surface::ring(Clip rect, glm::vec4 color, float width, float radius) const
{
	if (color.a <= 0.f || size(rect).x <= 0.f || size(rect).y <= 0.f)
		return;
	const float w = std::min({std::max(1.f, width), size(rect).x * 0.5f, size(rect).y * 0.5f});
	if (!(w > 0.f))
		return;
	const float r = std::min({std::max(0.f, radius), size(rect).x * 0.5f, size(rect).y * 0.5f});
	m_out.box(rect.rect, {}, {}, color, r, w, 0.f, m_clip);
}

void Surface::frame(Clip rect, glm::vec4 face, glm::vec4 border, float width, float radius) const
{
	if (rect.empty())
		return;
	const float w = border.a > 0.f ? std::min({std::max(1.f, width), size(rect).x * 0.5f, size(rect).y * 0.5f}) : 0.f;
	const float r = std::min({std::max(0.f, radius), size(rect).x * 0.5f, size(rect).y * 0.5f});
	if (face.a <= 0.f && w <= 0.f)
		return;
	m_out.box(rect.rect, face, face, border, r, w, 0.f, m_clip);
}

void Surface::box(Clip rect, glm::vec4 topColor, glm::vec4 bottomColor, glm::vec4 border,
	float borderWidth, float radius, float bevel) const
{
	if (rect.empty())
		return;
	const float w = border.a > 0.f
		? std::min({std::max(1.f, borderWidth), size(rect).x * 0.5f, size(rect).y * 0.5f}) : 0.f;
	const float r = std::min({std::max(0.f, radius), size(rect).x * 0.5f, size(rect).y * 0.5f});
	if (topColor.a <= 0.f && bottomColor.a <= 0.f && w <= 0.f)
		return;
	m_out.box(rect.rect, topColor, bottomColor, border, r, w, bevel, m_clip);
}

void Surface::shadow(Clip rect, float radius, float spread, float alpha) const
{
	if (rect.empty() || !(spread > 0.f) || !(alpha > 0.f))
		return;
	if (std::min(size(rect).x, size(rect).y) < 4.f)
		return;
	// Keep shadow geometry inside the surface clip so HUD / component bounds never overflow.
	const float offsetY = spread * 0.20f;
	const float margin = std::min({spread,
		rect.rect.x - m_clip.rect.x,
		m_clip.rect.z - rect.rect.z,
		rect.rect.y + offsetY - m_clip.rect.y,
		m_clip.rect.w - (rect.rect.w + offsetY)});
	if (!(margin >= 1.f))
		return;
	const float r = std::min({std::max(0.f, radius), size(rect).x * 0.5f, size(rect).y * 0.5f});
	const glm::vec4 cast{rect.rect.x, rect.rect.y + offsetY, rect.rect.z, rect.rect.w + offsetY};
	m_out.shadow(cast, style::shadowColor(alpha), r, margin, m_clip);
}

void Surface::label(Clip rect, std::string_view text, style::TextRole role, glm::vec4 color) const
{
	fittedLabel(rect, text, role, color, 0.f);
}

float Surface::fittedWidth(std::string_view text, style::TextRole role, float available,
						   FittedText &fitted) const
{
	const float roleScale = glyphScale(role);
	fitted = fitText(m_font, text, role, m_scale * m_fontScale, available);
	const auto font = m_font.forRole(role);
	float width = font.measure(text.substr(0, fitted.bytes), roleScale);
	if (fitted.elided)
		width += font.measure("...", roleScale);
	return width;
}

void Surface::labelAligned(Clip rect, std::string_view text, style::TextRole role, glm::vec4 color,
						   float alignX) const
{
	fittedLabel(rect, text, role, color, alignX);
}

void Surface::fittedLabel(Clip rect, std::string_view text, style::TextRole role, glm::vec4 color,
						  float alignX, bool dropShadow) const
{
	const float line = style::lineHeight(role) * m_scale;
	if (text.empty() || size(rect).x <= 0.f || size(rect).y + 0.001f < line * 0.5f)
		return;
	FittedText fitted{};
	const float width = fittedWidth(text, role, size(rect).x, fitted);
	const float roleScale = glyphScale(role);
	const auto font = m_font.forRole(role);
	const float x = rect.rect.x + std::max(0.f, size(rect).x - width) * std::clamp(alignX, 0.f, 1.f);
	const float y = centeredLineTop(rect, role, m_scale);
	const auto prefix = text.substr(0, fitted.bytes);
	const float advance = fitted.elided ? font.measure(prefix, roleScale) : 0.f;
	if (dropShadow)
	{
		const float offset = std::max(1.f, px(1.f));
		const glm::vec4 inkShadow = style::shadowColor(0.65f * color.a);
		font.paint(m_out, {x, y + offset}, prefix, inkShadow, roleScale, m_clip, rect);
		if (fitted.elided)
			font.paint(m_out, {x + advance, y + offset}, "...", inkShadow, roleScale, m_clip, rect);
	}
	font.paint(m_out, {x, y}, prefix, color, roleScale, m_clip, rect);
	if (fitted.elided)
		font.paint(m_out, {x + advance, y}, "...", color, roleScale, m_clip, rect);
}

float Surface::wrappedLineHeight(style::TextRole role) const
{
	return (style::lineHeight(role) + m_theme.space.xxs) * m_scale;
}

TextBlock Surface::layoutTextBlock(Clip rect, std::string_view text, style::TextRole role,
	int maxLines, bool ellipsize) const
{
	TextBlock block;
	const float line = style::lineHeight(role) * m_scale;
	const float pitch = wrappedLineHeight(role);
	const int capacity = std::min({maxLines, int(block.lines.size()),
		1 + int(std::floor((size(rect).y - line + 0.001f) / pitch))});
	if (capacity > 0)
		block.page = paginateText(m_font, text, role, m_scale * m_fontScale, size(rect).x,
			std::span(block.lines).first(size_t(capacity)), ellipsize);
	return block;
}

void Surface::paintTextBlock(Clip rect, std::string_view text, style::TextRole role,
	glm::vec4 color, const TextBlock &block) const
{
	const float line = style::lineHeight(role) * m_scale;
	const float pitch = wrappedLineHeight(role);
	const float roleScale = glyphScale(role);
	const auto font = m_font.forRole(role);
	for (int index = 0; index < block.page.count; ++index)
	{
		const auto &wrapped = block.lines[size_t(index)];
		const float top = rect.rect.y + float(index) * pitch;
		const Clip band{{rect.rect.x, top, rect.rect.z, std::min(rect.rect.w, top + line)}};
		const glm::vec2 origin(band.rect);
		const auto piece = text.substr(wrapped.begin, wrapped.end - wrapped.begin);
		font.paint(m_out, origin, piece, color, roleScale, m_clip, band);
		if (wrapped.elided)
			font.paint(m_out, {origin.x + font.measure(piece, roleScale), origin.y}, "...", color,
				roleScale, m_clip, band);
	}
}

int Surface::wrappedLabel(Clip rect, std::string_view text, style::TextRole role, glm::vec4 color,
	int maxLines) const
{
	const auto block = layoutTextBlock(rect, text, role, maxLines, true);
	paintTextBlock(rect, text, role, color, block);
	return block.page.count;
}

void Surface::backdrop(Clip bounds, glm::vec4 color) const
{
	fill(bounds, color, 0.f);
}

void Surface::card(Clip rect, bool raised) const
{
	if (rect.empty())
		return;
	const auto &p = m_theme.palette;
	const float radius = px(raised ? m_theme.size.radiusMedium : m_theme.size.radiusLarge);
	shadow(rect, radius, px(raised ? 5.f : 9.f), raised ? 0.22f : 0.40f);
	glm::vec4 base = raised ? p.surfaceRaised : p.surface;
	base.a = raised ? m_theme.overlay.raised : m_theme.overlay.card;
	const glm::vec4 rim = raised ? style::withAlpha(p.divider, 0.85f) : style::mixColor(p.divider, p.border, 0.35f);
	box(rect, base, base, rim, px(m_theme.size.borderWidth), radius, raised ? 0.25f : 0.38f);
}

void Surface::well(Clip rect, float radius) const
{
	if (rect.empty())
		return;
	const auto &p = m_theme.palette;
	const float r = radius >= 0.f ? radius : px(m_theme.size.radiusSmall);
	box(rect, p.surfaceSunken, p.surfaceSunken, style::withAlpha(p.divider, 0.65f),
		px(m_theme.size.borderWidth), r, -0.75f);
}

Clip Surface::cardContent(Clip rect) const
{
	return inset(rect, px(m_theme.space.xl));
}

void Surface::sectionHeader(Clip rect, std::string_view title, style::TextRole role) const
{
	if (size(rect).y < px(m_theme.space.xs))
		return;
	const auto &p = m_theme.palette;
	const bool isTitle = role == style::TextRole::Title;
	const Clip line{{rect.rect.x, rect.rect.y, rect.rect.z,
		std::min(rect.rect.w, rect.rect.y + style::lineHeight(role) * m_scale)}};
	const glm::vec4 ink = isTitle ? p.ink : style::mixColor(p.ink, p.borderStrong, 0.22f);
	fittedLabel(line, title, role, ink, 0.f, isTitle);
	const float ruleWidth = px(m_theme.size.borderWidth);
	const float rule = std::min(rect.rect.w - ruleWidth, line.rect.w + px(m_theme.space.xs));
	if (rule >= rect.rect.y)
		fill({{rect.rect.x, rule, rect.rect.z, rule + ruleWidth}},
			isTitle ? style::withAlpha(p.divider, 0.90f) : style::withAlpha(p.divider, 0.55f), 0.f);
}

void Surface::divider(Clip rect) const
{
	const float thickness = px(m_theme.size.borderWidth);
	if (size(rect).y < thickness)
		return;
	const float y = std::min(rect.rect.y + size(rect).y * 0.5f, rect.rect.w - thickness);
	fill({{rect.rect.x, y, rect.rect.z, y + thickness}}, style::withAlpha(m_theme.palette.divider, 0.70f), 0.f);
}

void Surface::pill(Clip rect, glm::vec4 face, glm::vec4 border, std::string_view text,
	style::TextRole role, glm::vec4 textColor) const
{
	if (rect.empty())
		return;
	const float r = std::min(px(m_theme.size.radiusSmall), size(rect).y * 0.35f);
	box(rect, face, face, border, border.a > 0.f ? px(m_theme.size.borderWidth) : 0.f, r, -0.35f);
	const float pad = std::min(px(m_theme.space.sm), size(rect).x * 0.25f);
	fittedLabel({{rect.rect.x + pad, rect.rect.y, rect.rect.z - pad, rect.rect.w}}, text, role, textColor, 0.5f);
}

void Surface::keycap(Clip rect, std::string_view keyText) const
{
	if (rect.empty())
		return;
	const auto &p = m_theme.palette;
	const float r = std::min(px(m_theme.size.radiusSmall), size(rect).y * 0.30f);
	box(rect, p.control, p.control, style::mixColor(p.divider, p.border, 0.45f),
		px(m_theme.size.borderWidth), r, 0.85f);
	const float pad = std::min(px(m_theme.space.xs), size(rect).x * 0.2f);
	fittedLabel({{rect.rect.x + pad, rect.rect.y, rect.rect.z - pad, rect.rect.w - px(1.5f)}},
		keyText, style::TextRole::Count, p.ink, 0.5f, false);
}

void Surface::toggleSwitch(Clip rect, bool on, style::State state, bool focused, float knobPos) const
{
	if (rect.empty())
		return;
	const auto &p = m_theme.palette;
	const auto settled = style::settleState(state);
	const bool isDisabled = style::disabled(settled);
	const float trackH = std::min(size(rect).y, px(16.f));
	const float trackW = std::min(size(rect).x, trackH * 1.90f);
	if (trackH < 4.f || trackW < trackH)
		return;
	const Clip track = anchor(rect, {trackW, trackH}, {1.f, 0.5f});
	const float pos = (knobPos >= 0.f && knobPos <= 1.f) ? knobPos : (on ? 1.f : 0.f);
	// Tactile rounded-square hardware switch with smooth slide interpolation.
	const float radius = std::min(px(3.f), trackH * 0.30f);
	const glm::vec4 offFace = style::toggleFace(m_theme, settled, false);
	const glm::vec4 onFace = style::toggleFace(m_theme, settled, true);
	const glm::vec4 trackFace = isDisabled ? offFace : style::mixColor(offFace, onFace, pos);
	const glm::vec4 trackRim = focused ? p.focus
		: (isDisabled ? p.border : style::mixColor(p.border, style::scaleRgb(p.accent, 0.78f), pos));
	const float trackBevel = isDisabled ? -0.65f : (-0.65f + 0.90f * pos);
	box(track, trackFace, trackFace, trackRim, px(m_theme.size.borderWidth), radius, trackBevel);

	const float pad = std::max(2.f, px(2.f));
	const float knobSize = std::max(2.f, trackH - 2.f * pad);
	const float knobX = track.rect.x + pad + (trackW - 2.f * pad - knobSize) * pos;
	const Clip knob = rectangle({knobX, track.rect.y + pad}, {knobSize, knobSize});
	const glm::vec4 knobFace = isDisabled ? p.inkDisabled : style::mixColor(p.inkMuted, p.ink, pos);
	box(knob, knobFace, knobFace, style::withAlpha(p.surfaceSunken, 0.55f),
		px(0.75f), std::max(1.f, radius - 1.f), 0.75f);
}

void Surface::button(Clip rect, std::string_view text, style::ButtonVariant variant,
					 style::State state, std::string_view value, float hoverFeedback,
					 float toggleKnobPos) const
{
	if (rect.empty())
		return;
	const auto settled = style::settleState(state);
	const auto tokens = style::buttonTokens(m_theme, variant, settled);
	const auto &palette = m_theme.palette;
	const bool isDisabled = style::disabled(settled);
	const bool hovered = style::has(settled, style::State::Hovered);
	const bool pressed = style::has(settled, style::State::Pressed);
	const bool focused = style::has(settled, style::State::Focused);
	const bool filled = tokens.text == palette.inkOnAccent;
	const bool emphasized = filled || (variant == style::ButtonVariant::DangerOutline && !isDisabled);
	const float radius = px(m_theme.size.radiusMedium);
	const float borderW = px(m_theme.size.borderWidth);

	const float hoverAmt = (!isDisabled && hovered && !pressed)
		? style::kButtonHoverEntryOpacity + (1.f - style::kButtonHoverEntryOpacity) * std::clamp(hoverFeedback, 0.f, 1.f)
		: 0.f;

	if (tokens.face.a > 0.f || tokens.border.a > 0.f)
	{
		glm::vec4 face = tokens.face;
		float bevel = 0.f;
		if (isDisabled)
			bevel = -0.35f;
		else if (variant == style::ButtonVariant::Quiet)
		{
			face = style::withAlpha(palette.surfaceRaised, pressed ? 0.80f : 0.62f * hoverAmt);
			bevel = pressed ? -0.30f : 0.22f * hoverAmt;
		}
		else if (filled)
		{
			// Crisp physical 3D block-button lip with smooth hover illumination.
			face = hoverAmt > 0.f ? style::mixColor(tokens.face, style::scaleRgb(tokens.face, 1.09f), hoverAmt) : tokens.face;
			bevel = pressed ? -0.45f : 0.88f;
		}
		else if (variant == style::ButtonVariant::DangerOutline)
		{
			face = hoverAmt > 0.f ? style::mixColor(palette.surfaceSunken, palette.error, 0.16f * hoverAmt) : tokens.face;
			bevel = pressed ? -0.45f : 0.70f;
		}
		else // Secondary carved stone button
		{
			face = hoverAmt > 0.f ? style::mixColor(palette.control, style::scaleRgb(palette.control, 1.18f), hoverAmt) : tokens.face;
			bevel = pressed ? -0.45f : 0.78f;
		}
		glm::vec4 rim = tokens.border;
		if (variant == style::ButtonVariant::Quiet && (hovered || pressed))
			rim = style::withAlpha(palette.divider, pressed ? 0.85f : 0.85f * hoverAmt);
		else if (filled && !isDisabled)
		{
			const glm::vec4 baseRim = style::scaleRgb(tokens.face, 0.68f);
			rim = hoverAmt > 0.f ? style::mixColor(baseRim, palette.borderStrong, 0.65f * hoverAmt) : baseRim;
		}
		else if (!isDisabled && variant == style::ButtonVariant::Secondary && hoverAmt > 0.f)
			rim = style::mixColor(palette.border, palette.borderStrong, hoverAmt);
		box(rect, face, face, rim, borderW, radius, bevel);
	}

	if (focused)
	{
		if (filled)
		{
			// Clean flush dark keyline + crisp warm-ivory ring with zero outer fringe.
			ring(rect, palette.surfaceSunken, px(m_theme.size.borderWidth + m_theme.size.focusRing), radius);
			const Clip innerFocus = inset(rect, borderW);
			ring(innerFocus, palette.focus, px(m_theme.size.focusRing), std::max(0.f, radius - borderW));
		}
		else
		{
			const float focusInset = variant == style::ButtonVariant::DangerOutline
				? px(m_theme.size.borderStrongWidth + m_theme.size.borderWidth) : borderW;
			const Clip focus = inset(rect, focusInset);
			ring(focus, palette.focus, px(m_theme.size.focusRing), std::max(0.f, radius - focusInset));
		}
	}

	const float pad = std::min(px(m_theme.space.md), size(rect).x * 0.25f);
	// Optically center cap-height at rest (+0.5px) and sink +1.5px when physically pressed.
	const float shiftY = (!isDisabled && variant != style::ButtonVariant::Quiet)
		? (pressed ? px(1.5f) : px(0.5f)) : 0.f;
	Clip label = Clip{{rect.rect.x + pad, rect.rect.y + shiftY, rect.rect.z - pad, rect.rect.w + shiftY}}.intersect(rect);
	if (!value.empty())
	{
		const bool isBooleanToggle = (value == "On" || value == "Off") && size(label).x >= px(120.f);
		if (isBooleanToggle)
		{
			const bool isOn = value == "On";
			const float switchW = px(32.f);
			const float textW = m_font.forRole(style::TextRole::Caption).measure(value, glyphScale(style::TextRole::Caption));
			const float gap = px(m_theme.space.sm);
			const float totalRight = switchW + gap + textW + px(m_theme.space.xs);
			const Clip switchRect{{label.rect.z - switchW, rect.rect.y, label.rect.z, rect.rect.w}};
			const Clip stateTextRect{{label.rect.z - totalRight, label.rect.y, switchRect.rect.x - gap, label.rect.w}};
			label.rect.z = std::max(label.rect.x, stateTextRect.rect.x - pad);
			fittedLabel(stateTextRect, value, style::TextRole::Caption,
				isDisabled ? palette.inkDisabled : (isOn ? palette.accent : palette.inkMuted), 1.f);
			toggleSwitch(switchRect, isOn, settled, false, toggleKnobPos);
		}
		else
		{
			const float pillPad = px(m_theme.space.md);
			const float measured = m_font.forRole(style::TextRole::Action).measure(value, glyphScale(style::TextRole::Action));
			const float valueWidth = std::min(size(label).x * 0.52f, measured + 2.f * pillPad + px(m_theme.space.xxs));
			const float pillH = std::min(size(rect).y - px(7.f), px(20.f));
			const Clip valueBounds{{label.rect.z - valueWidth, rect.rect.y, label.rect.z, rect.rect.w}};
			label.rect.z = std::max(label.rect.x, valueBounds.rect.x - pad);
			if (pillH >= px(13.f) && size(valueBounds).x >= px(24.f) && !filled)
			{
				const Clip badge = anchor(valueBounds, {size(valueBounds).x, pillH}, {1.f, 0.5f});
				const glm::vec4 badgeBorder = hovered ? style::withAlpha(palette.borderStrong, 0.55f)
					: style::withAlpha(palette.divider, 0.85f);
				pill(badge, palette.surfaceSunken, badgeBorder, value, style::TextRole::Action,
					isDisabled ? palette.inkDisabled : palette.ink);
			}
			else
				fittedLabel(valueBounds, value, style::TextRole::Action, tokens.text, 1.f);
		}
	}
	fittedLabel(label, text, emphasized ? style::TextRole::Action : style::TextRole::Body,
		tokens.text, value.empty() ? 0.5f : 0.f, false);
}

void Surface::listRow(Clip rect, std::string_view title, std::string_view trailing,
					  style::State state, std::optional<style::Status> status) const
{
	if (rect.empty())
		return;
	const auto &p = m_theme.palette;
	const auto tokens = style::rowTokens(m_theme, state);
	const bool isSelected = style::has(state, style::State::Selected);
	const bool isHovered = style::has(state, style::State::Hovered);
	const float radius = px(m_theme.size.radiusSmall);
	if (tokens.face.a > 0.f)
	{
		if (isSelected)
		{
			const glm::vec4 fillFace = style::mixColor(p.surfaceRaised, p.accent, 0.12f);
			box(rect, fillFace, fillFace, style::withAlpha(p.borderStrong, 0.40f),
				px(m_theme.size.borderWidth), radius, 0.18f);
		}
		else if (isHovered)
			box(rect, p.surfaceRaised, p.surfaceRaised, {}, 0.f, radius, 0.15f);
		else
			fill(rect, tokens.face, radius);
	}
	if (isSelected)
	{
		const float barW = std::max(2.f, px(m_theme.size.borderStrongWidth + 1.f));
		const float insetY = std::min(px(3.f), size(rect).y * 0.18f);
		fill({{rect.rect.x + px(1.f), rect.rect.y + insetY,
			std::min(rect.rect.z, rect.rect.x + px(1.f) + barW), rect.rect.w - insetY}},
			p.accent, barW * 0.5f);
	}
	const auto layout = listRowTextLayout(rect, trailing, status.has_value());
	if (status && !layout.indicator.empty())
		statusIndicator(layout.indicator, *status, {});
	const glm::vec4 trailingColor = status ? style::mixColor(tokens.trailing, style::statusColor(m_theme, *status), 0.35f)
		: tokens.trailing;
	fittedLabel(layout.value, trailing, style::TextRole::Caption, trailingColor, 1.f);
	fittedLabel(layout.label, title, isSelected ? style::TextRole::Action : style::TextRole::Body, tokens.text, 0.f);
}

ListRowTextLayout Surface::listRowTextLayout(Clip rect, std::string_view trailing, bool semanticMarker) const
{
	ListRowTextLayout layout{};
	const float leader = px(m_theme.size.borderStrongWidth) + px(m_theme.space.sm);
	const float left = std::min(rect.rect.x + leader, rect.rect.z);
	layout.label = {{left, rect.rect.y, std::max(left, rect.rect.z - px(m_theme.space.sm)), rect.rect.w}};
	if (!trailing.empty())
	{
		const float measured = m_font.forRole(style::TextRole::Caption).measure(trailing,
			glyphScale(style::TextRole::Caption));
		const float marker = semanticMarker ? px(2.f * m_theme.space.sm) : 0.f;
		const float width = std::min(measured + marker + px(m_theme.space.xxs),
			size(layout.label).x * (semanticMarker ? 0.54f : 0.5f));
		auto &label = layout.label.rect;
		layout.value = {{std::max(label.x, label.z - width), label.y, label.z, label.w}};
		label.z = std::max(label.x, layout.value.rect.x - px(m_theme.space.sm));
		if (semanticMarker)
		{
			layout.indicator = layout.value;
			layout.value = noticeTextBounds(layout.value);
			layout.indicator.rect.z = layout.value.rect.x;
		}
	}
	return layout;
}

float formFieldHeight(const style::Theme &theme, float scale, bool hasMessage)
{
	const float s = scale > 0.f ? scale : 1.f;
	const float line = style::lineHeight(style::TextRole::Caption) * s;
	return line + theme.size.controlHeight * s + (hasMessage ? line + theme.space.xxs * s : 0.f);
}

void Surface::formField(Clip rect, std::string_view label, std::string_view value,
						style::Validation validation, style::State state,
						std::string_view message) const
{
	const float s = m_scale;
	const float labelHeight = style::lineHeight(style::TextRole::Caption) * s;
	const float messageHeight = labelHeight + m_theme.space.xxs * s;
	const float wellTop = rect.rect.y + labelHeight;
	const bool showMessage = !message.empty() &&
		rect.rect.w - messageHeight - wellTop >= m_theme.size.controlHeight * s;
	Clip labelLine = lineBelow(rect, labelHeight);
	Clip messageLine = {{rect.rect.x, rect.rect.w - labelHeight, rect.rect.z, rect.rect.w}};
	Clip well = {{rect.rect.x, wellTop, rect.rect.z,
		std::max(wellTop, showMessage ? rect.rect.w - messageHeight : rect.rect.w)}};
	const auto tokens = style::fieldTokens(m_theme, state, validation);
	const bool focused = !style::disabled(state) && style::has(state, style::State::Focused);
	if (labelLine.rect.w > labelLine.rect.y)
		Surface::label(labelLine, label, style::TextRole::Caption,
			focused ? m_theme.palette.ink : m_theme.palette.inkMuted);
	const float radius = px(m_theme.size.radiusSmall);
	const float borderWidth = validation != style::Validation::None || focused
		? px(m_theme.size.borderStrongWidth) : px(m_theme.size.borderWidth);
	box(well, tokens.face, tokens.face, tokens.border, borderWidth, radius, -0.78f);
	if (focused && validation != style::Validation::None)
		ring(inset(well, borderWidth + px(m_theme.size.borderWidth)), m_theme.palette.focus,
			px(m_theme.size.focusRing), std::max(0.f, radius - borderWidth));
	Clip inner = inset(well, px(m_theme.space.sm));
	fittedLabel(inner, value, style::TextRole::Body, tokens.text, 0.f);
	if (showMessage && messageLine.rect.y < messageLine.rect.w)
		fittedLabel(messageLine, message, style::TextRole::Caption,
			style::validationColor(m_theme, validation), 0.f);
}

void Surface::statusIndicator(Clip rect, style::Status status, std::string_view text) const
{
	if (rect.empty())
		return;
	const float dot = std::min(px(m_theme.space.sm + 1.f), std::min(size(rect).x, size(rect).y));
	if (dot > 0.f)
	{
		const float y = rect.rect.y + (size(rect).y - dot) * 0.5f;
		const glm::vec4 c = style::statusColor(m_theme, status);
		box({{rect.rect.x, y, rect.rect.x + dot, y + dot}},
			c, style::scaleRgb(c, 0.84f), {}, 0.f, dot * 0.5f, 0.45f);
	}
	const float textLeft = rect.rect.x + (dot > 0.f ? dot + px(m_theme.space.sm) : 0.f);
	Clip textRect = {{std::min(textLeft, rect.rect.z), rect.rect.y, rect.rect.z, rect.rect.w}};
	fittedLabel(textRect, text, style::TextRole::Body, m_theme.palette.ink, 0.f);
}

Clip Surface::noticeTextBounds(Clip rect) const
{
	rect.rect.x = std::min(rect.rect.z, rect.rect.x + px(2.f * m_theme.space.sm));
	return rect;
}

void Surface::notice(Clip rect, style::Status status, std::string_view text) const
{
	if (rect.empty())
		return;
	Clip firstLine = rect;
	firstLine.rect.w = std::min(rect.rect.w, rect.rect.y + px(style::lineHeight(style::TextRole::Body)));
	statusIndicator(firstLine, status, {});
	wrappedLabel(noticeTextBounds(rect), text, style::TextRole::Body, m_theme.palette.ink, kMaxWrappedLines);
}

void Surface::progress(Clip rect, float value, bool pending, float phase) const
{
	if (rect.empty())
		return;
	const auto &p = m_theme.palette;
	const float radius = std::min(px(m_theme.size.radiusSmall), size(rect).y * 0.5f);
	box(rect, p.surfaceSunken, p.surfaceSunken,
		p.divider, px(m_theme.size.borderWidth), radius, -0.65f);
	const Clip inner = inset(rect, px(m_theme.size.borderWidth));
	if (inner.empty())
		return;
	const float innerR = std::min(radius, size(inner).y * 0.5f);
	if (!pending)
	{
		const auto filled = progressFill(inner, value);
		if (!filled.empty())
			box(filled, p.accent, p.accent, {}, 0.f, innerR, 0.35f);
		return;
	}
	const float width = std::min(size(inner).x, std::max(px(12.f), size(inner).x * 0.30f));
	const float travel = std::max(0.f, size(inner).x - width);
	const float x = inner.rect.x + travel * std::clamp(phase, 0.f, 1.f);
	box({{x, inner.rect.y, x + width, inner.rect.w}},
		p.pending, p.pending, {}, 0.f, innerR, 0.35f);
}

void Surface::toast(Clip rect, const Toast &entry) const
{
	if (rect.empty())
		return;
	const auto &p = m_theme.palette;
	const float radius = px(m_theme.size.radiusMedium);
	shadow(rect, radius, px(10.f), 0.46f);
	glm::vec4 face = p.surfaceRaised;
	face.a = m_theme.overlay.toast;
	box(rect, face, face, style::mixColor(p.divider, p.border, 0.45f),
		px(m_theme.size.borderWidth), radius, 0.35f);
	const float accent = std::min(px(m_theme.size.borderStrongWidth + m_theme.space.xxs), size(rect).x);
	const glm::vec4 tone = style::statusColor(m_theme, entry.status);
	if (accent > 0.f)
	{
		const float insetY = std::min(px(4.f), size(rect).y * 0.15f);
		fill({{rect.rect.x + px(2.f), rect.rect.y + insetY,
			std::min(rect.rect.z, rect.rect.x + px(2.f) + accent), rect.rect.w - insetY}},
			tone, accent * 0.5f);
	}
	Clip body = inset(rect, px(m_theme.space.md));
	body.rect.x = std::min(body.rect.x + accent + px(2.f), body.rect.z);
	if (!body.empty())
	{
		const float titleHeight = style::lineHeight(style::TextRole::Body) * m_scale;
		Clip title = lineBelow(body, titleHeight);
		fittedLabel(title, entry.title, style::TextRole::Action, p.ink, 0.f, true);
		if (!entry.body.empty() && title.rect.w < body.rect.w)
		{
			Clip detail = {{body.rect.x, title.rect.w, body.rect.z, body.rect.w}};
			fittedLabel(detail, entry.body, style::TextRole::Caption, p.inkMuted, 0.f);
		}
	}
	if (entry.lifetime > 0.f && size(rect).y >= px(24.f))
	{
		const float remaining = std::clamp(1.f - entry.age / entry.lifetime, 0.f, 1.f);
		const float barH = std::max(1.5f, px(2.f));
		const float leftX = std::min(rect.rect.z, rect.rect.x + px(2.f) + accent + px(4.f));
		const float rightX = std::max(leftX, rect.rect.z - std::min(radius, size(rect).x * 0.2f));
		const Clip track{{leftX, rect.rect.w - barH - px(2.f), rightX, rect.rect.w - px(2.f)}};
		if (!track.empty())
			fill(progressFill(track, remaining), style::withAlpha(tone, 0.72f), barH * 0.5f);
	}
}

void Surface::tooltip(Clip bounds, glm::vec2 pointer, std::string_view text) const
{
	const auto &p = m_theme.palette;
	const auto extent = tooltipExtent(m_font, text, m_theme, m_scale, m_fontScale);
	const auto layout = tooltipLayout(bounds, pointer, extent, px(m_theme.space.xs));
	if (layout.rect.empty())
		return;
	const float radius = px(m_theme.size.radiusMedium);
	shadow(layout.rect, radius, px(7.f), 0.44f);
	glm::vec4 tipFace = p.surfaceSunken;
	tipFace.a = m_theme.overlay.card;
	const glm::vec4 rim = style::mixColor(p.border, p.borderStrong, 0.35f);
	box(layout.rect, tipFace, tipFace, rim, px(m_theme.size.borderWidth), radius, 0.20f);
	fittedLabel(inset(layout.rect, px(m_theme.space.xs)), text, style::TextRole::Caption,
		p.ink, 0.5f, true);
}

void Surface::confirmation(const ConfirmationLayout &layout, std::string_view title,
						   std::string_view body, int bodyLines, bool destructive) const
{
	const auto &p = m_theme.palette;
	const float radius = px(m_theme.size.radiusLarge);
	shadow(layout.panel, radius, px(10.f), 0.45f);
	glm::vec4 face = p.surface;
	face.a = m_theme.overlay.card;
	const glm::vec4 rim = destructive
		? style::mixColor(p.divider, p.error, 0.55f)
		: style::mixColor(p.divider, p.border, 0.45f);
	const float bw = px(m_theme.size.borderWidth);
	box(layout.panel, face, face, rim, bw, radius, 0.38f);
	// Integrated subtle header band (Factorio/Hytale window architecture, no floating neon stripe).
	const float headerBottom = std::min(layout.body.rect.y - px(m_theme.space.xs),
		layout.title.rect.w + px(m_theme.space.sm));
	if (headerBottom > layout.panel.rect.y + bw)
	{
		const float headerR = std::max(0.f, radius - bw);
		const Clip headerBand{{layout.panel.rect.x + bw, layout.panel.rect.y + bw,
			layout.panel.rect.z - bw, headerBottom}};
		const glm::vec4 headerFace = destructive
			? style::mixColor(p.surfaceRaised, p.error, 0.08f)
			: p.surfaceRaised;
		fill(headerBand, headerFace, headerR);
		// Square off the bottom corners of the header band so it meets the divider flush edge-to-edge.
		const float squareTop = std::max(headerBand.rect.y + headerR, headerBottom - std::max(headerR, px(4.f)));
		if (squareTop < headerBottom)
			fill({{headerBand.rect.x, squareTop, headerBand.rect.z, headerBottom}}, headerFace, 0.f);
		fill({{layout.panel.rect.x + bw, headerBottom - bw, layout.panel.rect.z - bw, headerBottom}},
			style::withAlpha(p.divider, 0.85f), 0.f);
	}
	fittedLabel(layout.title, title, style::TextRole::Heading,
		destructive ? style::mixColor(p.ink, p.error, 0.25f) : p.ink, 0.f, true);
	if (bodyLines == 1)
		fittedLabel(layout.body, body, style::TextRole::Body, p.inkMuted, 0.f);
	else
		wrappedLabel(layout.body, body, style::TextRole::Body, p.inkMuted, bodyLines);
}

SlotGeometry resolveSlotGeometry(Clip bounds, const style::Theme &theme, const SlotView &slot)
{
	SlotGeometry result;
	const float side = std::min(size(bounds).x, size(bounds).y);
	if (!(side > 0.f) || !std::isfinite(side))
		return result;
	using Art = style::SlotArt;
	const auto state = style::slotTokens(theme, slot.state);
	const float unit = side / theme.size.slot;
	result.frame = bounds;
	result.unit = unit;
	result.borderWidth = std::min(side * 0.5f, std::max(1.f, state.borderWidth * unit));
	const bool details = side >= Art::detailThreshold;
	float innerInset = result.borderWidth + unit;
	if (details && state.focused)
	{
		const float focusInset = std::max(Art::focusInset * unit, innerInset);
		result.focus = inset(bounds, focusInset);
		result.focusWidth = std::max(1.f, unit);
		innerInset = focusInset + result.focusWidth + unit;
	}
	auto body = inset(bounds, innerInset);
	if (body.empty())
		return result;

	// Reserve the left semantic/interaction rail only for status marks, disabled or pressed cues
	// so ordinary selected and hovered slots keep their 3D voxel cubes dead-center.
	const bool showInteractionMark = state.interaction == style::SlotInteraction::Disabled ||
		state.interaction == style::SlotInteraction::Pressed;
	if (details && (state.mark != style::SlotMark::None || showInteractionMark))
	{
		const float rail = Art::rail * unit;
		const float row = size(body).y / 3.f;
		const glm::vec2 origin(body.rect);
		if (state.mark != style::SlotMark::None)
			result.semantic = rectangle(origin, {rail - unit, row});
		if (showInteractionMark)
			result.interaction = rectangle(origin + glm::vec2(0.f, row), {rail - unit, row});
		body.rect.x += rail;
	}
	if (details && (slot.progress || slot.durability))
	{
		const float height = Art::progressHeight * unit;
		result.progress = {{body.rect.x, body.rect.w - height, body.rect.z, body.rect.w}};
		body.rect.w -= height + unit;
	}
	// When a semantic status owns the outer border (Pending / Error), reserve a sleek
	// centered horizontal parchment selection bar along the lower edge inside the slot.
	if (details && state.selected && state.mark != style::SlotMark::None)
	{
		const float selH = 2.f * unit;
		const float selW = std::max(selH, size(body).x * 0.46f);
		const float selX = body.rect.x + (size(body).x - selW) * 0.5f;
		result.selection = {{selX, body.rect.w - selH, selX + selW, body.rect.w}};
		body.rect.w -= selH + unit;
	}
	if (body.empty() || slot.empty())
		return result;
	const float icon = std::min({Art::icon * unit, size(body).x, size(body).y});
	result.icon = anchor(body, glm::vec2(icon), {0.5f, 0.5f});
	if (details && slot.count > 1)
		result.count = anchor(body, {Art::countWidth * unit, Art::countHeight * unit}, {1.f, 1.f});
	return result;
}

void Surface::slot(Clip rect, const SlotView &entry) const
{
	const auto geometry = resolveSlotGeometry(rect, m_theme, entry);
	if (geometry.frame.empty())
		return;
	const auto &p = m_theme.palette;
	const auto tokens = style::slotTokens(m_theme, entry.state);
	const float unit = geometry.unit;
	const float radius = std::min(m_theme.size.radiusSmall * unit, size(geometry.frame).x * 0.18f);

	// Carved stone slot well; selected slots warm softly with parchment highlight.
	glm::vec4 face = tokens.face;
	float bevel = -0.82f;
	if (tokens.selected)
	{
		face = style::mixColor(tokens.face, p.borderStrong, 0.14f);
		bevel = -0.45f;
	}
	else if (tokens.interaction == style::SlotInteraction::Hover ||
		tokens.interaction == style::SlotInteraction::Pressed)
	{
		face = p.control;
		bevel = tokens.interaction == style::SlotInteraction::Pressed ? -0.60f : 0.25f;
	}
	box(geometry.frame, face, face, tokens.border, geometry.borderWidth, radius, bevel);

	const auto font = m_font.forRole(style::TextRole::Count);
	const float authored = style::typeScale(style::TextRole::Count) * unit * m_fontScale;
	const float line = style::lineHeight(style::TextRole::Count) * unit;

	// Optional hotbar key number (1-9) in top-left corner when unobstructed.
	if (entry.hotkey >= 1 && entry.hotkey <= 9 && geometry.semantic.empty() &&
		size(geometry.frame).x >= 26.f)
	{
		const char digit = static_cast<char>('0' + entry.hotkey);
		const float keyScale = authored * 0.68f;
		const float insetKey = !geometry.focus.empty()
			? (geometry.focus.rect.x - geometry.frame.rect.x) + geometry.focusWidth + unit
			: geometry.borderWidth + 1.5f * unit;
		const Clip keyArea{{geometry.frame.rect.x + insetKey, geometry.frame.rect.y + insetKey,
			geometry.frame.rect.x + insetKey + 10.f * unit, geometry.frame.rect.y + insetKey + 11.f * unit}};
		const glm::vec4 keyColor = tokens.selected ? p.borderStrong : style::withAlpha(p.inkMuted, 0.72f);
		font.paint(m_out, glm::vec2(keyArea.rect), std::string_view(&digit, 1), keyColor, keyScale, m_clip, keyArea);
	}

	if (!geometry.icon.empty())
	{
		const uint32_t layers = m_atlasLayers ? m_atlasLayers : UINT32_MAX;
		const auto status = entry.icon ? iconStatus(*entry.icon, m_out.atlasGeneration(), layers)
			: IconStatus::MissingLayer;
		if (entry.icon && drawable(status))
		{
			if (entry.icon->layer < static_cast<uint32_t>(TextureType::COUNT))
			{
				const auto type = static_cast<TextureType>(entry.icon->layer);
				if (blockShape(type) == BlockShape::Cube)
				{
					const auto topFace = blockTopFace(type);
					m_out.blockIcon(geometry.icon.rect, *entry.icon, static_cast<uint32_t>(topFace),
						blockTintFlags(type, topFace), tokens.tint, m_clip);
				}
				else
					m_out.icon(geometry.icon.rect, *entry.icon, tokens.tint, m_clip,
						blockUsesGrassTint(type) ? 1.f : (blockIsFoliage(type) ? 2.f : 0.f));
			}
			else
				m_out.icon(geometry.icon.rect, *entry.icon, tokens.tint, m_clip);
		}
		else
		{
			fill(geometry.icon, p.surfaceRaised, std::min(2.f * unit, size(geometry.icon).x * 0.2f));
			const std::string_view fallback(&kFallbackGlyph, 1);
			const auto origin = glm::vec2(geometry.icon.rect) +
				(size(geometry.icon) - glm::vec2(font.measure(fallback, authored), line)) * 0.5f;
			font.paint(m_out, origin, fallback, tokens.indicator, authored, m_clip, geometry.icon);
		}
	}
	if (!geometry.count.empty())
	{
		char badge[8]{};
		const auto count = formatCount(entry.count, badge);
		const float width = font.measure(count, authored);
		const float padding = 1.5f * unit;
		const float factor = width > 0.f ? std::clamp((size(geometry.count).x - 2.f * padding) / width, 0.f, 1.f) : 1.f;
		const auto boxRect = anchor(geometry.count, {width * factor + 2.f * padding, size(geometry.count).y}, {1.f, 1.f});
		const float pillR = std::min(2.f * unit, size(boxRect).y * 0.35f);
		box(boxRect, style::withAlpha(p.surfaceSunken, 0.92f), style::withAlpha(p.surfaceSunken, 0.96f),
			style::withAlpha(p.divider, 0.55f), std::max(0.75f, 0.75f * unit), pillR, 0.f);
		const glm::vec2 textOrigin{boxRect.rect.x + padding, boxRect.rect.y + (size(boxRect).y - line * factor) * 0.5f};
		font.paint(m_out, textOrigin + glm::vec2(0.f, std::max(0.75f, unit)), count,
			style::shadowColor(0.75f), authored * factor, m_clip, boxRect);
		font.paint(m_out, textOrigin, count, tokens.indicator, authored * factor, m_clip, boxRect);
	}
	if (!geometry.progress.empty())
	{
		const float value = progressFraction(entry.progress.value_or(entry.durability.value_or(0.f)));
		const glm::vec4 color = entry.progress ? p.accent
			: (value > 0.5f ? p.ok : (value > 0.2f ? p.warning : p.error));
		const float barR = size(geometry.progress).y * 0.5f;
		fill(geometry.progress, p.surfaceSunken, barR);
		fill(progressFill(geometry.progress, value), color, barR);
	}

	const auto mark = [&](Clip area, float x, float y, float w, float h, glm::vec4 ink) {
		const auto span = size(area);
		fill(rectangle(glm::vec2(area.rect) + span * glm::vec2(x, y), span * glm::vec2(w, h)), ink, 0.f);
	};
	if (!geometry.semantic.empty())
	{
		if (tokens.mark == style::SlotMark::Rejected)
		{
			mark(geometry.semantic, 0.33f, 0.06f, 0.33f, 0.5f, p.error);
			mark(geometry.semantic, 0.33f, 0.7f, 0.33f, 0.22f, p.error);
		}
		else
			for (const float x : {0.f, 0.37f, 0.74f})
				mark(geometry.semantic, x, 0.3f, 0.25f, 0.2f, p.pending);
	}
	if (!geometry.interaction.empty())
	{
		if (tokens.interaction == style::SlotInteraction::Disabled)
			for (int step = 0; step < 4; ++step)
				mark(geometry.interaction, 0.13f + 0.18f * float(step),
					0.68f - 0.18f * float(step), 0.28f, 0.14f, p.inkDisabled);
		else
			mark(geometry.interaction, 0.f, 0.44f,
				tokens.interaction == style::SlotInteraction::Pressed ? 1.f : 0.5f, 0.21f, p.ink);
	}
	fill(geometry.selection, p.borderStrong, std::min(unit, size(geometry.selection).y * 0.5f));
	ring(geometry.focus, p.focus, geometry.focusWidth, std::max(0.f, radius - unit));
}

void Surface::slotGrid(const SlotGrid &grid, std::span<const SlotView> entries, int focused) const
{
	for (int row = 0; row < grid.rows; ++row)
		for (int column = 0; column < grid.columns; ++column)
		{
			const int index = row * grid.columns + column;
			const auto cell = slotCell(grid, column, row);
			if (cell.empty())
				continue;
			SlotView view = index < int(entries.size()) ? entries[size_t(index)] : SlotView{};
			if (index == focused)
				view.state |= style::State::Focused;
			slot(cell, view);
		}
}

void Surface::crosshair(Clip viewport, glm::vec4 color, std::optional<glm::vec4> outline) const
{
	const glm::vec2 center = glm::vec2(viewport.rect) + size(viewport) * 0.5f;
	const float arm = px(m_theme.size.crosshair + 0.5f);
	const float halfThickness = std::max(1.f, px(m_theme.size.borderWidth + 0.25f)) * 0.5f;
	const auto paint = [&](float length, float width, glm::vec4 ink) {
		const glm::vec2 horizontal{length, width}, vertical{width, length};
		fill(rectangle(center - horizontal, 2.f * horizontal), ink, 0.f);
		fill(rectangle(center - vertical, 2.f * vertical), ink, 0.f);
	};
	if (outline)
	{
		const float border = std::max(1.f, px(m_theme.size.borderWidth));
		paint(arm + border, halfThickness + border, *outline);
	}
	paint(arm, halfThickness, color);
}
} // namespace gameui
