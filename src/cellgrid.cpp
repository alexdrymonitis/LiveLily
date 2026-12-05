#include "cellgrid.h"
#include <cstring>
#include <cstdio>
#include <map>
#include <ostream>

namespace {

std::string hex(Color c)
{
	char buf[16];
	std::snprintf(buf, sizeof(buf), "#%02x%02x%02x", c.r, c.g, c.b);
	return buf;
}

// the colors of a grid get letters in the order they first appear, listed with their values
class Palette
{
	public:
		char letter(Color c)
		{
			std::string key = hex(c);
			auto it = letters.find(key);
			if (it != letters.end()) return it->second;
			static const std::string available = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
			char l = (order.size() < available.size() ? available[order.size()] : '?');
			letters[key] = l;
			order.push_back(key);
			return l;
		}
		std::string legend() const
		{
			std::string s;
			for (const std::string& key : order) s += (s.empty() ? "" : " ") + std::string(1, letters.at(key)) + "=" + key;
			return s;
		}
	private:
		std::map<std::string, char> letters;
		std::vector<std::string> order;
};

std::string rtrim(const std::string& s)
{
	size_t end = s.find_last_not_of(' ');
	return (end == std::string::npos ? std::string() : s.substr(0, end + 1));
}

const char* shapeName(GridCursor::Shape shape)
{
	switch (shape) {
		case GridCursor::Shape::block: return "block";
		case GridCursor::Shape::bar: return "bar";
		case GridCursor::Shape::underline: return "underline";
		case GridCursor::Shape::outline: return "outline";
		default: return "none";
	}
}

}

void dumpGrid(std::ostream& out, const std::string& title, const CellGrid& grid)
{
	Palette palette;
	// the text and its colors, row by row, without the empty rows at the end
	int lastRow = -1;
	for (int row = 0; row < grid.rows; row++) {
		for (int col = 0; col < grid.cols; col++) {
			if (!grid.at(row, col).ch.empty()) lastRow = row;
		}
	}
	std::vector<std::string> textRows, colorRows;
	for (int row = 0; row <= lastRow; row++) {
		std::string text, colors;
		for (int col = 0; col < grid.cols; col++) {
			const GridCell& cell = grid.at(row, col);
			text += (cell.ch.empty() ? std::string(" ") : cell.ch);
			colors += (cell.ch.empty() || cell.ch == " " ? ' ' : palette.letter(cell.color));
		}
		textRows.push_back(rtrim(text));
		colorRows.push_back(rtrim(colors));
	}
	std::vector<std::string> layers;
	auto rect = [&](const char* kind, const GridRect& r) {
		std::string s = std::string(kind) + " row " + std::to_string(r.row) + " col " + std::to_string(r.col) + " rows " + std::to_string(r.numRows)
			+ " cols " + (r.toEnd ? std::string("end") : std::to_string(r.numCols)) + " color " + std::string(1, palette.letter(r.color));
		if (r.alpha != 255) s += " alpha " + std::to_string(r.alpha);
		layers.push_back(s);
	};
	for (const GridRect& r : grid.backgrounds) rect("background", r);
	for (const GridSpan& span : grid.selections) {
		layers.push_back("selection row " + std::to_string(span.row) + " col " + std::to_string(span.col) + " \"" + span.text + "\" on "
				+ std::string(1, palette.letter(span.background)) + " in " + std::string(1, palette.letter(span.textColor)));
	}
	for (const GridRect& r : grid.outlines) rect("outline", r);
	for (const GridMark& mark : grid.marks) {
		layers.push_back("mark row " + std::to_string(mark.row) + " col " + std::to_string(mark.col) + " \"" + mark.cell.ch + "\" in "
				+ std::string(1, palette.letter(mark.cell.color)));
	}
	if (grid.cursor.shape != GridCursor::Shape::none) {
		std::string s = std::string("cursor ") + shapeName(grid.cursor.shape) + " row " + std::to_string(grid.cursor.row) + " col " + std::to_string(grid.cursor.col)
			+ " color " + std::string(1, palette.letter(grid.cursor.color));
		if (grid.cursor.inRow) s += " in row before col " + std::to_string(grid.cursor.splitCol);
		if (!grid.cursor.charOnTop.empty()) s += " with \"" + grid.cursor.charOnTop + "\" in " + std::string(1, palette.letter(grid.cursor.charColor));
		layers.push_back(s);
	}
	out << "--- " << title << " (" << grid.rows << " rows, " << grid.cols << " columns)\n";
	out << "colors: " << palette.legend() << "\n";
	for (const std::string& row : textRows) out << "|" << row << "\n";
	out << "colors of the text:\n";
	for (const std::string& row : colorRows) out << "|" << row << "\n";
	for (const std::string& layer : layers) out << layer << "\n";
}

//--------------------------------------------------------------
namespace {
// a word at a time (FNV-1a on 64-bit words, with the high bits folded in, so that every bit of a word changes the hash)
uint64_t addWord(uint64_t hash, uint64_t word)
{
	hash ^= word;
	hash *= 1099511628211ULL;
	return hash ^ (hash >> 32);
}
uint64_t addBytes(uint64_t hash, const void* data, size_t size)
{
	const unsigned char* bytes = (const unsigned char*)data;
	for (size_t i = 0; i < size; i++) hash = addWord(hash, bytes[i]);
	return hash;
}
uint64_t addInt(uint64_t hash, int64_t value) { return addWord(hash, (uint64_t)value); }
// a string of up to 7 characters (a cell's character, which is one, or a few bytes of UTF-8) is one word with its length
uint64_t addString(uint64_t hash, const std::string& str)
{
	if (str.size() <= 7) {
		uint64_t word = str.size();
		for (size_t i = 0; i < str.size(); i++) word |= (uint64_t)(unsigned char)str[i] << (8 * (i + 1));
		return addWord(hash, word);
	}
	return addBytes(addInt(hash, (int64_t)str.size()), str.data(), str.size());
}
uint64_t addColor(uint64_t hash, Color color) { return addWord(hash, ((uint64_t)color.r << 24) | ((uint64_t)color.g << 16) | ((uint64_t)color.b << 8) | color.a); }
uint64_t addRect(uint64_t hash, const GridRect& rect)
{
	for (int value : {rect.row, rect.col, rect.numRows, rect.numCols, (int)rect.toEnd, rect.alpha, (int)rect.outline, (int)rect.snap}) hash = addInt(hash, value);
	return addColor(hash, rect.color);
}
}

uint64_t fingerprintAddWord(uint64_t hash, uint64_t word)
{
	return addWord(hash, word);
}

uint64_t fingerprintAdd(uint64_t hash, double value)
{
	uint64_t bits;
	static_assert(sizeof(bits) == sizeof(value), "a double is 64 bits");
	std::memcpy(&bits, &value, sizeof(bits));
	return addWord(hash, bits);
}

uint64_t gridFingerprint(const CellGrid& grid, uint64_t hash)
{
	hash = addInt(addInt(hash, grid.rows), grid.cols);
	// a cell's character and color in one word, when the character fits in 4 bytes (it is one character of UTF-8)
	for (const GridCell& cell : grid.cells) {
		const Color& c = cell.color;
		uint64_t color = ((uint64_t)c.r << 24) | ((uint64_t)c.g << 16) | ((uint64_t)c.b << 8) | c.a;
		if (cell.ch.size() <= 3) {
			uint64_t word = cell.ch.size();
			for (size_t i = 0; i < cell.ch.size(); i++) word |= (uint64_t)(unsigned char)cell.ch[i] << (8 * (i + 1));
			hash = addWord(hash, (word << 32) | color);
		}
		else {
			hash = addColor(addString(hash, cell.ch), cell.color);
		}
		if (cell.style != 0) hash = addInt(hash, cell.style);
	}
	hash = addInt(hash, (int64_t)grid.backgrounds.size());
	for (const GridRect& rect : grid.backgrounds) hash = addRect(hash, rect);
	hash = addInt(hash, (int64_t)grid.selections.size());
	for (const GridSpan& span : grid.selections) {
		hash = addColor(addColor(addString(addInt(addInt(hash, span.row), span.col), span.text), span.background), span.textColor);
		hash = addInt(hash, span.snap);
	}
	hash = addInt(hash, (int64_t)grid.outlines.size());
	for (const GridRect& rect : grid.outlines) hash = addRect(hash, rect);
	hash = addInt(hash, (int64_t)grid.marks.size());
	for (const GridMark& mark : grid.marks) hash = addColor(addString(addInt(addInt(hash, mark.row), mark.col), mark.cell.ch), mark.cell.color);
	const GridCursor& cursor = grid.cursor;
	for (int value : {(int)cursor.shape, cursor.row, cursor.col, (int)cursor.inRow, cursor.splitCol}) hash = addInt(hash, value);
	return addColor(addColor(addString(hash, cursor.charOnTop), cursor.color), cursor.charColor);
}

uint64_t paintFingerprint(const GridPaint& paint, uint64_t hash)
{
	const GridGeometry& g = paint.geometry;
	for (double value : {(double)g.x, (double)g.y, (double)g.cellWidth, (double)g.cellHeight, (double)g.descent, (double)g.toEndWidth,
			(double)g.textInset, (double)g.rowOffset, (double)g.snapCursor, (double)g.cursorShift}) {
		hash = fingerprintAdd(hash, value);
	}
	hash = addInt(addInt(addInt(hash, (int)paint.part), paint.fromCol), paint.toCol);
	return (paint.grid ? gridFingerprint(*paint.grid, hash) : hash);
}
