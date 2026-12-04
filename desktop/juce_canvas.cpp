#include "juce_canvas.h"
#include "cellgrid.h"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <map>
#include <unordered_map>

namespace {

class JuceFont : public Font, public std::enable_shared_from_this<JuceFont>
{
	public:
		JuceFont(JuceCanvas& canvas, juce::Typeface::Ptr typeface, int size)
			: canvas(canvas), font(juce::FontOptions(typeface).withPointHeight((float)size)) {}

		// text shaped once, at the origin, and drawn where it goes with a translation, which JUCE combines with the position of every glyph
		// so it is drawn exactly as if it was shaped there (the editor draws the same runs of text in every frame)
		void draw(const std::string& text, float x, float y) override
		{
			if (text.empty()) return;
			// while the canvas records (see JuceCanvas::startRecording()), the text is recorded with this font, which it keeps
			if (canvas.isRecording()) {
				canvas.recordText(shared_from_this(), text, x, y);
				return;
			}
			juce::Graphics* g = canvas.graphics();
			if (g == nullptr) return;
			// at a whole pixel: JUCE rasterises glyphs at a fractional place differently depending on where the paint starts
			// and a frame is painted by regions (see App::changedRegions()), so text at a fractional place would change from frame
			// to frame (it shook while the score played, as the score and the window took turns being painted)
			shaped(text).glyphs.draw(*g, juce::AffineTransform::translation(std::round(x), std::round(y)));
		}
		// by the advances of the glyphs, each rounded to a whole pixel, as openFrameworks measured them
		float width(const std::string& text) override
		{
			return shaped(text).width;
		}
		// the height and the bounds of text as openFrameworks measured them (ofTrueTypeFont::getStringBoundingBox()), which the editor's cells
		// and the layout of the score were made with: every glyph spans from the baseline minus the height of its ink
		// down to the lower of the baseline and the bottom of its ink (so a glyph below the baseline counts its descent twice)
		// with the width of the advances
		float height(const std::string& text) override { return std::round(bounds(text, 0, 0).height); }
		Rect bounds(const std::string& text, float x, float y) override
		{
			juce::GlyphArrangement glyphs;
			glyphs.addLineOfText(font, juce::String::fromUTF8(text.c_str()), x, y);
			float minY = y, maxY = y, right = x;
			for (int i = 0; i < glyphs.getNumGlyphs(); i++) {
				const juce::PositionedGlyph& glyph = glyphs.getGlyph(i);
				right = std::max(right, x + std::round(glyph.getRight() - x));
				juce::Path path;
				glyph.createPath(path);
				if (path.isEmpty()) continue;
				juce::Rectangle<float> ink = path.getBounds();
				float inkTop = ink.getY() - y, inkBottom = ink.getBottom() - y;
				minY = std::min(minY, y - (inkBottom - inkTop));
				maxY = std::max(maxY, y + inkBottom);
			}
			return {x, minY, right - x, maxY - minY};
		}
		// measured once for each text, as the score asks for the ink of its articulations every frame (see Notes::drawArticulations())
		Rect ink(const std::string& text) override
		{
			auto cached = inks.find(text);
			if (cached != inks.end()) return cached->second;
			juce::GlyphArrangement glyphs;
			glyphs.addLineOfText(font, juce::String::fromUTF8(text.c_str()), 0, 0);
			juce::Rectangle<float> box;
			bool any = false;
			for (int i = 0; i < glyphs.getNumGlyphs(); i++) {
				juce::Path path;
				glyphs.getGlyph(i).createPath(path);
				if (path.isEmpty()) continue;
				box = (any ? box.getUnion(path.getBounds()) : path.getBounds());
				any = true;
			}
			Rect measured{box.getX(), box.getY(), box.getWidth(), box.getHeight()};
			inks[text] = measured;
			return measured;
		}
		float lineHeight() override { return font.getHeight(); }

	private:
		JuceCanvas& canvas;
		juce::Font font;
		std::map<std::string, Rect> inks;

		// text shaped with this font, at the origin: its glyphs at the advances rounded to whole pixels, as openFrameworks drew text
		// (so that the text of the editor stays in its cells, which are as wide as a rounded advance), and its width
		struct Shaped {
			juce::GlyphArrangement glyphs;
			float width = 0;
		};
		// shaping (with HarfBuzz) is most of the cost of drawing text, so the texts drawn are kept, up to a number of them
		// after which they are all shaped again as they are drawn (the editor draws the same few hundred runs in every frame)
		static constexpr size_t maxShaped = 4096;
		std::unordered_map<std::string, Shaped> shapedTexts;

		const Shaped& shaped(const std::string& text)
		{
			auto cached = shapedTexts.find(text);
			if (cached != shapedTexts.end()) return cached->second;
			if (shapedTexts.size() >= maxShaped) shapedTexts.clear();
			Shaped& result = shapedTexts[text];
			result.glyphs.addLineOfText(font, juce::String::fromUTF8(text.c_str()), 0, 0);
			float pen = 0;
			for (int i = 0; i < result.glyphs.getNumGlyphs(); i++) {
				juce::PositionedGlyph& glyph = result.glyphs.getGlyph(i);
				float advance = std::round(glyph.getRight() - glyph.getLeft());
				glyph.moveBy(pen - glyph.getLeft(), 0);
				pen += advance;
			}
			result.width = pen;
			return result;
		}
};

}

juce::Typeface::Ptr JuceCanvas::typeface(const std::string& path)
{
	auto it = typefaces.find(path);
	if (it != typefaces.end()) return it->second;
	juce::File file(juce::String((std::filesystem::path(resources) / path).string()));
	juce::MemoryBlock data;
	juce::Typeface::Ptr face;
	if (file.loadFileAsData(data)) face = juce::Typeface::createSystemTypefaceFor(data.getData(), data.getSize());
	typefaces[path] = face;
	return face;
}

std::shared_ptr<Font> JuceCanvas::loadFont(const std::string& path, int size)
{
	juce::Typeface::Ptr face = typeface(path);
	if (face == nullptr || size <= 0) return noFont();
	return std::make_shared<JuceFont>(*this, face, size);
}

void JuceCanvas::setColor(Color color)
{
	if (recording) { Command c{Command::Kind::color}; c.color = color; record(c); return; }
	if (g) g->setColour(juce::Colour(color.r, color.g, color.b, color.a));
}

void JuceCanvas::line(float x1, float y1, float x2, float y2)
{
	if (recording) { record({Command::Kind::line, {x1, y1, x2, y2}}); return; }
	if (g) g->drawLine(x1, y1, x2, y2, lineWidthNow);
}

void JuceCanvas::rect(float x, float y, float width, float height)
{
	if (recording) { record({Command::Kind::rect, {x, y, width, height}}); return; }
	if (!g) return;
	juce::Rectangle<float> r(x, y, width, height);
	if (fill) g->fillRect(r);
	else g->drawRect(r, lineWidthNow);
}

void JuceCanvas::circle(float x, float y, float radius)
{
	if (recording) { record({Command::Kind::circle, {x, y, radius}}); return; }
	if (!g) return;
	// centered on a whole pixel, as text is drawn at one (see JuceFont::draw()), so that a small circle (e.g. a dot of a note)
	// is the same in every paint
	x = std::round(x);
	y = std::round(y);
	if (fill) g->fillEllipse(x - radius, y - radius, radius * 2, radius * 2);
	else g->drawEllipse(x - radius, y - radius, radius * 2, radius * 2, lineWidthNow);
}

void JuceCanvas::quad(float x1, float y1, float x2, float y2, float x3, float y3, float x4, float y4)
{
	if (recording) { record({Command::Kind::quad, {x1, y1, x2, y2, x3, y3, x4, y4}}); return; }
	if (!g) return;
	// the corners are those of a strip of two triangles (the first three, and the last three), filled as one shape, around its outline,
	// as two triangles filled with antialiasing leave a seam where they meet (a light line across a beam)
	juce::Path p;
	p.startNewSubPath(x1, y1);
	p.lineTo(x2, y2);
	p.lineTo(x4, y4);
	p.lineTo(x3, y3);
	p.closeSubPath();
	g->fillPath(p);
}

void JuceCanvas::beginShape()
{
	if (recording) { record({Command::Kind::beginShape}); return; }
	shape.clear();
	shapeStarted = false;
}

void JuceCanvas::vertex(float x, float y)
{
	if (recording) { record({Command::Kind::vertex, {x, y}}); return; }
	if (!shapeStarted) {
		shape.startNewSubPath(x, y);
		shapeStarted = true;
	}
	else shape.lineTo(x, y);
}

void JuceCanvas::bezierVertex(float cx1, float cy1, float cx2, float cy2, float x, float y)
{
	if (recording) { record({Command::Kind::bezierVertex, {cx1, cy1, cx2, cy2, x, y}}); return; }
	if (!shapeStarted) {
		shape.startNewSubPath(x, y);
		shapeStarted = true;
		return;
	}
	shape.cubicTo(cx1, cy1, cx2, cy2, x, y);
}

void JuceCanvas::endShape(bool close)
{
	if (recording) { Command c{Command::Kind::endShape}; c.flag = close; record(c); return; }
	if (close) shape.closeSubPath();
	if (g && shapeStarted) {
		if (fill) g->fillPath(shape);
		else g->strokePath(shape, juce::PathStrokeType(lineWidthNow));
	}
	shape.clear();
	shapeStarted = false;
}

void JuceCanvas::polyline(const std::vector<std::pair<float, float>>& points)
{
	if (recording) { Command c{Command::Kind::polyline}; c.points = points; record(c); return; }
	if (!g || points.size() < 2) return;
	juce::Path p;
	p.startNewSubPath(points[0].first, points[0].second);
	for (size_t i = 1; i < points.size(); i++) p.lineTo(points[i].first, points[i].second);
	g->strokePath(p, juce::PathStrokeType(lineWidthNow));
}

void JuceCanvas::push()
{
	if (recording) { record({Command::Kind::push}); return; }
	if (g) g->saveState();
}

void JuceCanvas::pop()
{
	if (recording) { record({Command::Kind::pop}); return; }
	if (g) g->restoreState();
}

void JuceCanvas::translate(float x, float y)
{
	if (recording) { record({Command::Kind::translate, {x, y}}); return; }
	if (g) g->addTransform(juce::AffineTransform::translation(x, y));
}

void JuceCanvas::scale(float x, float y)
{
	if (recording) { record({Command::Kind::scale, {x, y}}); return; }
	if (g) g->addTransform(juce::AffineTransform::scale(x, y));
}

//--------------------------------------------------------------
bool JuceCanvas::startRecording()
{
	recorded.clear();
	recordedTransform = juce::AffineTransform();
	recordedTransforms.clear();
	recordedArea = {};
	recordedAny = false;
	recordedPrint = fingerprintStart;
	recordedLineWidth = lineWidthNow;
	lineWidthRecorded = lineWidthNow;
	recordedFill = fill;
	recording = true;
	return true;
}

uint64_t JuceCanvas::stopRecording()
{
	recording = false;
	return recordedPrint;
}

void JuceCanvas::recordArea(juce::Rectangle<float> area)
{
	// with the width of lines on either side, and a pixel of antialiasing
	area = area.expanded(lineWidthRecorded + 1).transformedBy(recordedTransform);
	recordedArea = (recordedAny ? recordedArea.getUnion(area) : area);
	recordedAny = true;
}

Rect JuceCanvas::recordedBounds()
{
	if (!recordedAny) return {};
	return {recordedArea.getX(), recordedArea.getY(), recordedArea.getWidth(), recordedArea.getHeight()};
}

void JuceCanvas::record(Command command)
{
	// what it covers, and the transformation it changes
	const float* v = command.v;
	auto points = [&](int count) {
		juce::Rectangle<float> area(v[0], v[1], 0, 0);
		for (int i = 1; i < count; i++) area = area.getUnion(juce::Rectangle<float>(v[i * 2], v[i * 2 + 1], 0, 0));
		recordArea(area);
	};
	switch (command.kind) {
		case Command::Kind::lineWidth: lineWidthRecorded = v[0]; break;
		case Command::Kind::line: points(2); break;
		case Command::Kind::rect: recordArea({v[0], v[1], v[2], v[3]}); break;
		case Command::Kind::circle: recordArea({v[0] - v[2], v[1] - v[2], v[2] * 2, v[2] * 2}); break;
		case Command::Kind::quad: points(4); break;
		case Command::Kind::vertex: points(1); break;
		case Command::Kind::bezierVertex: points(3); break;
		case Command::Kind::polyline:
			for (const auto& point : command.points) recordArea({point.first, point.second, 0, 0});
			break;
		case Command::Kind::push: recordedTransforms.push_back(recordedTransform); break;
		case Command::Kind::pop:
			if (!recordedTransforms.empty()) {
				recordedTransform = recordedTransforms.back();
				recordedTransforms.pop_back();
			}
			break;
		// as JUCE adds a transformation (see translate() and scale()): the new one first, then the one there was
		case Command::Kind::translate: recordedTransform = juce::AffineTransform::translation(v[0], v[1]).followedBy(recordedTransform); break;
		case Command::Kind::scale: recordedTransform = juce::AffineTransform::scale(v[0], v[1]).followedBy(recordedTransform); break;
		case Command::Kind::text:
			if (command.font) {
				// the ink of the text (measured once for every text, see JuceFont::ink()), from its baseline, and its advance
				Rect ink = command.font->ink(command.text);
				float width = std::max(ink.width + std::max(0.0f, ink.x), command.font->width(command.text));
				recordArea(juce::Rectangle<float>(v[0] + std::min(0.0f, ink.x), v[1] + ink.y, width - std::min(0.0f, ink.x), ink.height));
			}
			break;
		default: break;
	}
	uint64_t print = fingerprintAddWord(recordedPrint, (uint64_t)command.kind);
	for (float value : command.v) print = fingerprintAdd(print, value);
	Color c = command.color;
	print = fingerprintAddWord(print, ((uint64_t)c.r << 24) | ((uint64_t)c.g << 16) | ((uint64_t)c.b << 8) | c.a);
	print = fingerprintAddWord(print, command.flag);
	for (const auto& point : command.points) print = fingerprintAdd(fingerprintAdd(print, point.first), point.second);
	for (char ch : command.text) print = fingerprintAddWord(print, (unsigned char)ch);
	// the font by its address, which is that of another font when the views load their fonts again (e.g. with another size)
	print = fingerprintAddWord(print, (uint64_t)(uintptr_t)command.font.get());
	recordedPrint = print;
	recorded.push_back(std::move(command));
}

void JuceCanvas::recordText(std::shared_ptr<Font> font, const std::string& text, float x, float y)
{
	Command c{Command::Kind::text, {x, y}};
	c.text = text;
	c.font = std::move(font);
	record(std::move(c));
}

void JuceCanvas::replay()
{
	recording = false;
	setLineWidth(recordedLineWidth);
	setFill(recordedFill);
	for (const Command& c : recorded) {
		const float* v = c.v;
		switch (c.kind) {
			case Command::Kind::color: setColor(c.color); break;
			case Command::Kind::lineWidth: setLineWidth(v[0]); break;
			case Command::Kind::fill: setFill(c.flag); break;
			case Command::Kind::line: line(v[0], v[1], v[2], v[3]); break;
			case Command::Kind::rect: rect(v[0], v[1], v[2], v[3]); break;
			case Command::Kind::circle: circle(v[0], v[1], v[2]); break;
			case Command::Kind::quad: quad(v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7]); break;
			case Command::Kind::beginShape: beginShape(); break;
			case Command::Kind::vertex: vertex(v[0], v[1]); break;
			case Command::Kind::bezierVertex: bezierVertex(v[0], v[1], v[2], v[3], v[4], v[5]); break;
			case Command::Kind::endShape: endShape(c.flag); break;
			case Command::Kind::polyline: polyline(c.points); break;
			case Command::Kind::push: push(); break;
			case Command::Kind::pop: pop(); break;
			case Command::Kind::translate: translate(v[0], v[1]); break;
			case Command::Kind::scale: scale(v[0], v[1]); break;
			case Command::Kind::text: if (c.font) c.font->draw(c.text, v[0], v[1]); break;
		}
	}
}
