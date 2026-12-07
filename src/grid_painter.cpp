#include "grid_painter.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace {

Canvas& cv() { return *Canvas::current; }

void setColor(Color color, float brightness, int alpha = 255)
{
	Color c = atBrightness(color, brightness);
	if (alpha != 255) c.a = (uint8_t)alpha;
	cv().setColor(c);
}

// the baseline of the text of a row, computed in the order the editor computed it, so that it is the same float
float baselineOf(const GridGeometry& g, int row)
{
	return ((row + g.rowOffset + 1) * g.cellHeight) + g.y - g.descent;
}

float rowTop(const GridGeometry& g, int row, bool snap)
{
	float top = ((row + g.rowOffset) * g.cellHeight) + g.y;
	return snap ? (float)(int)top : top;
}

void paintRect(const GridRect& rect, const GridGeometry& g, float brightness)
{
	setColor(rect.color, brightness, rect.alpha);
	if (rect.outline) cv().setFill(false);
	float width = (rect.toEnd ? g.toEndWidth - (rect.col * g.cellWidth) : rect.numCols * g.cellWidth);
	cv().rect(g.x + (rect.col * g.cellWidth), rowTop(g, rect.row, rect.snap), width, rect.numRows * g.cellHeight);
	if (rect.outline) cv().setFill(true);
}

// the block elements of Unicode (U+2580 to U+259F, e.g. the half blocks of a QR code drawn in a terminal) are drawn as rectangles
// of their cells, as terminals draw them, as the font of the editor has none, and those of another font don't fill the cells
// and are as wide as their own font's characters, which distorted what they draw
// returns false for any other character
bool isBlockElement(const std::string& ch)
{
	return ch.size() == 3 && (uint8_t)ch[0] == 0xE2 && (uint8_t)ch[1] == 0x96 && (uint8_t)ch[2] >= 0x80 && (uint8_t)ch[2] <= 0x9F;
}

bool paintBlockElement(const std::string& ch, Color color, float brightness, float left, float top, float width, float height)
{
	if (!isBlockElement(ch)) return false;
	int code = (uint8_t)ch[2] - 0x80;
	// the parts of the cell to fill, as fractions of its width and height: left, top, right, bottom
	struct Part { float x0, y0, x1, y1; };
	std::vector<Part> parts;
	float alpha = 1;
	if (code == 0x00) parts.push_back({0, 0, 1, 0.5f});
	// lower one to seven eighths, and the full block
	else if (code <= 0x08) parts.push_back({0, 1 - (code / 8.0f), 1, 1});
	// left seven eighths to one eighth
	else if (code <= 0x0F) parts.push_back({0, 0, (16 - code) / 8.0f, 1});
	else if (code == 0x10) parts.push_back({0.5f, 0, 1, 1});
	// light, medium, and dark shade, as the full block with an alpha
	else if (code <= 0x13) {
		parts.push_back({0, 0, 1, 1});
		alpha = (code - 0x10) * 0.25f;
	}
	else if (code == 0x14) parts.push_back({0, 0, 1, 0.125f});
	else if (code == 0x15) parts.push_back({0.875f, 0, 1, 1});
	else {
		// the quadrants, by which of upper left, upper right, lower left, and lower right they fill
		static const int quadrants[10] = {0b0010, 0b0001, 0b1000, 0b1011, 0b1001, 0b1110, 0b1101, 0b0100, 0b0110, 0b0111};
		int q = quadrants[code - 0x16];
		if (q & 0b1000) parts.push_back({0, 0, 0.5f, 0.5f});
		if (q & 0b0100) parts.push_back({0.5f, 0, 1, 0.5f});
		if (q & 0b0010) parts.push_back({0, 0.5f, 0.5f, 1});
		if (q & 0b0001) parts.push_back({0.5f, 0.5f, 1, 1});
	}
	setColor(color, brightness, (int)(255 * alpha));
	// the edges are whole pixels, so that the blocks of cells next to each other meet without a gap or an overlap
	for (const Part& part : parts) {
		float x0 = std::round(left + (part.x0 * width)), x1 = std::round(left + (part.x1 * width));
		float y0 = std::round(top + (part.y0 * height)), y1 = std::round(top + (part.y1 * height));
		if (x1 > x0 && y1 > y0) cv().rect(x0, y0, x1 - x0, y1 - y0);
	}
	return true;
}

// the text of the cells of a row from a column to another, in runs of the same color and style, as the editor drew it token by token
// bold is drawn twice, one pixel apart, as the font of the editor has no bold face, and underline and strikethrough are lines
void paintText(const CellGrid& grid, const GridGeometry& g, Font& font, float brightness, int row, int fromCol, int toCol)
{
	float baseline = baselineOf(g, row);
	int col = fromCol;
	while (col < toCol) {
		const GridCell& first = grid.at(row, col);
		if (first.ch.empty()) {
			col++;
			continue;
		}
		if (isBlockElement(first.ch)) {
			paintBlockElement(first.ch, first.color, brightness, g.x + (col * g.cellWidth), rowTop(g, row, false), (float)g.cellWidth, g.cellHeight);
			col++;
			continue;
		}
		std::string run;
		int start = col;
		while (col < toCol && !grid.at(row, col).ch.empty() && !isBlockElement(grid.at(row, col).ch) &&
				grid.at(row, col).color == first.color && grid.at(row, col).style == first.style) {
			run += grid.at(row, col).ch;
			col++;
		}
		setColor(first.color, brightness);
		float x = g.x + g.textInset + (start * g.cellWidth);
		font.draw(run, x, baseline);
		if (first.style == 0) continue;
		if (first.style & CellStyle::bold) font.draw(run, x + 1, baseline);
		float width = (float)((col - start) * g.cellWidth);
		if (first.style & CellStyle::underline) {
			float y = baseline + std::max(1.0f, g.descent * 0.35f);
			cv().line(x, y, x + width, y);
		}
		if (first.style & CellStyle::strike) {
			float y = baseline - (g.cellHeight * 0.28f);
			cv().line(x, y, x + width, y);
		}
	}
}

void paintCursor(const GridCursor& cursor, const GridGeometry& g, float brightness)
{
	if (cursor.shape == GridCursor::Shape::none) return;
	float x = g.x + (cursor.col * g.cellWidth);
	float y = (g.snapCursor ? (float)(int)rowTop(g, cursor.row, false) : rowTop(g, cursor.row, false) + g.cursorShift);
	setColor(cursor.color, brightness);
	switch (cursor.shape) {
		case GridCursor::Shape::block:
			cv().rect(x, y, g.cellWidth, g.cellHeight);
			break;
		case GridCursor::Shape::outline:
			cv().setFill(false);
			cv().rect(x, y, g.cellWidth, g.cellHeight);
			cv().setFill(true);
			break;
		case GridCursor::Shape::underline:
			cv().line(x, y + g.cellHeight, x + g.cellWidth, y + g.cellHeight);
			break;
		case GridCursor::Shape::bar:
			cv().line(x, y, x, y + g.cellHeight);
			break;
		default:
			break;
	}
}

}

namespace CanvasGrid {

void paintGrid(const CellGrid& grid, const GridGeometry& g, Font& font, float brightness)
{
	for (const GridRect& rect : grid.backgrounds) paintRect(rect, g, brightness);
	for (int row = 0; row < grid.rows; row++) {
		if (grid.cursor.inRow && grid.cursor.row == row) {
			int split = std::clamp(grid.cursor.splitCol, 0, grid.cols);
			paintText(grid, g, font, brightness, row, 0, split);
			paintCursor(grid.cursor, g, brightness);
			paintText(grid, g, font, brightness, row, split, grid.cols);
		}
		else {
			paintText(grid, g, font, brightness, row, 0, grid.cols);
		}
		for (const GridSpan& span : grid.selections) {
			if (span.row != row) continue;
			setColor(span.background, brightness);
			cv().rect(g.x + (span.col * g.cellWidth), rowTop(g, row, span.snap), (int)span.text.size() * g.cellWidth, g.cellHeight);
			setColor(span.textColor, brightness);
			font.draw(span.text, g.x + g.textInset + (span.col * g.cellWidth), baselineOf(g, row));
		}
	}
	for (const GridRect& rect : grid.outlines) paintRect(rect, g, brightness);
	if (!grid.cursor.inRow) paintCursor(grid.cursor, g, brightness);
	for (const GridMark& mark : grid.marks) {
		setColor(mark.cell.color, brightness);
		font.draw(mark.cell.ch, g.x + g.textInset + (mark.col * g.cellWidth), baselineOf(g, mark.row));
	}
	if (!grid.cursor.charOnTop.empty() && grid.cursor.shape != GridCursor::Shape::none) {
		setColor(grid.cursor.charColor, brightness);
		font.draw(grid.cursor.charOnTop, g.x + g.textInset + (grid.cursor.col * g.cellWidth), baselineOf(g, grid.cursor.row));
	}
}

void paintGridBackgrounds(const CellGrid& grid, const GridGeometry& g, float brightness)
{
	for (const GridRect& rect : grid.backgrounds) paintRect(rect, g, brightness);
}

void paintGridText(const CellGrid& grid, const GridGeometry& g, Font& font, float brightness, int fromCol, int toCol)
{
	for (int row = 0; row < grid.rows; row++) paintText(grid, g, font, brightness, row, std::max(0, fromCol), std::min(grid.cols, toCol));
}

void paintGrids(const std::vector<GridPaint>& paints, Font& font, float brightness)
{
	for (const GridPaint& paint : paints) {
		if (!paint.grid) continue;
		switch (paint.part) {
			case GridPaint::Part::backgrounds:
				paintGridBackgrounds(*paint.grid, paint.geometry, brightness);
				break;
			case GridPaint::Part::text:
				paintGridText(*paint.grid, paint.geometry, font, brightness, paint.fromCol, paint.toCol);
				break;
			default:
				paintGrid(*paint.grid, paint.geometry, font, brightness);
				break;
		}
	}
}

}
