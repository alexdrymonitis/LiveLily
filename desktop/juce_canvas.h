#ifndef JUCE_CANVAS_H
#define JUCE_CANVAS_H

#include "canvas.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

// the canvas of the views with JUCE (see canvas.h), which draws with the Graphics of the paint it is given (see setGraphics())
// its fonts are files of LiveLily's resources (e.g. fonts/Bravura.otf), measured as openFrameworks measured them:
// widths by the advances of the glyphs, and heights and bounds by the ink of the glyphs
class JuceCanvas : public Canvas
{
	public:
		explicit JuceCanvas(const std::string& resourcesDirectory) : resources(resourcesDirectory) {}
		// the Graphics of the paint that draws, for as long as it draws
		void setGraphics(juce::Graphics* graphics) { g = graphics; }
		juce::Graphics* graphics() const { return g; }
		// a typeface of a font file of the resources, loaded once
		juce::Typeface::Ptr typeface(const std::string& path);

		std::shared_ptr<Font> loadFont(const std::string& path, int size) override;
		std::shared_ptr<Font> loadMusicFont(const std::string& path, int size) override { return loadFont(path, size); }
		void setColor(Color color) override;
		void setLineWidth(float width) override
		{
			if (recording) { record({Command::Kind::lineWidth, {width}}); return; }
			lineWidthNow = width;
		}
		void setFill(bool fillShapes) override
		{
			if (recording) { Command c{Command::Kind::fill}; c.flag = fillShapes; record(c); return; }
			fill = fillShapes;
		}
		void line(float x1, float y1, float x2, float y2) override;
		void rect(float x, float y, float width, float height) override;
		void circle(float x, float y, float radius) override;
		void quad(float x1, float y1, float x2, float y2, float x3, float y3, float x4, float y4) override;
		void beginShape() override;
		void vertex(float x, float y) override;
		void bezierVertex(float cx1, float cy1, float cx2, float cy2, float x, float y) override;
		void endShape(bool close) override;
		void polyline(const std::vector<std::pair<float, float>>& points) override;
		void push() override;
		void pop() override;
		void translate(float x, float y) override;
		void scale(float x, float y) override;
		bool startRecording() override;
		uint64_t stopRecording() override;
		void replay() override;
		Rect recordedBounds() override;
		// whether it records, and a text drawn with a font of it (see JuceFont::draw()), while it records
		bool isRecording() const { return recording; }
		void recordText(std::shared_ptr<Font> font, const std::string& text, float x, float y);

	private:
		// what is drawn while recording, in order, each call with its arguments, and the fingerprint of all of it
		struct Command {
			enum class Kind { color, lineWidth, fill, line, rect, circle, quad, beginShape, vertex, bezierVertex, endShape, polyline,
				push, pop, translate, scale, text };
			Kind kind;
			float v[8] = {0, 0, 0, 0, 0, 0, 0, 0};
			Color color{};
			bool flag = false;
			std::vector<std::pair<float, float>> points;
			std::string text;
			std::shared_ptr<Font> font;
		};
		bool recording = false;
		std::vector<Command> recorded;
		uint64_t recordedPrint = 0;
		// the line width and the fill when the recording started, which its replay starts from
		float recordedLineWidth = 1;
		// the line width as the recording goes (for its bounds)
		float lineWidthRecorded = 1;
		bool recordedFill = true;
		void record(Command command);
		// the transformation of what is recorded (as push(), pop(), translate() and scale() change it), and the bounds of what is recorded
		juce::AffineTransform recordedTransform;
		std::vector<juce::AffineTransform> recordedTransforms;
		juce::Rectangle<float> recordedArea;
		bool recordedAny = false;
		// adds a rectangle (in the coordinates of the drawing, before its transformation) to the bounds of what is recorded
		void recordArea(juce::Rectangle<float> area);
		std::string resources;
		juce::Graphics* g = nullptr;
		std::map<std::string, juce::Typeface::Ptr> typefaces;
		float lineWidthNow = 1;
		bool fill = true;
		juce::Path shape;
		bool shapeStarted = false;
};

#endif
