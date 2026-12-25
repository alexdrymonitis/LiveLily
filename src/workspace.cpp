#include "workspace.h"
#include "session.h"
#include "terminal.h"
#include "keys.h"
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <set>
#include <vector>

//--------------------------------------------------------------
void Workspace::setupFirstPane()
{
	editors.clear();
	editors[0] = Editor();
	editors[0].setActivity(true);
	editors[0].setID(0);
	editors[0].setPaneRow(0);
	editors[0].setPaneCol(0);
	numPanes.clear();
	numPanes[0] = 1;
	paneSplitOrientation = 0;
	maximizedWidthPane = maximizedHeightPane = -1;
}

//--------------------------------------------------------------
void Workspace::maximizePane(bool width)
{
	// with one pane there's nothing to make room for
	if (editors.size() < 2) return;
	if (width) maximizedWidthPane = session.whichPane;
	else maximizedHeightPane = session.whichPane;
	layout();
}

//--------------------------------------------------------------
void Workspace::equalizePanes()
{
	if (maximizedWidthPane < 0 && maximizedHeightPane < 0) return;
	maximizedWidthPane = maximizedHeightPane = -1;
	layout();
}

//--------------------------------------------------------------
void Workspace::layoutMaximized(float cellWidth, float cellHeight, float windowWidth, int maxNumLines)
{
	// the groups of panes are the rows (paneSplitOrientation 0, stacked, their panes side by side) or the columns (1, side by side,
	// their panes stacked), in the order of the keys of the panes; a pane that has all the width (or the height) leaves the others the
	// least they show: their line numbers and one character (or one line and their status line)
	WorkspaceHost::ScorePlacement score = host.scorePlacement();
	// the area of the panes: all the window, or the half the score leaves, as with one pane
	float areaX = 0, areaWidth = windowWidth;
	int areaLines = maxNumLines, firstLine = 0;
	if (score.visible) {
		if (score.orientation == 0) {
			areaWidth = windowWidth / 2;
			if (score.atStart) areaX = windowWidth - areaWidth;
		}
		else {
			areaLines = maxNumLines / 2;
			if (score.atStart) firstLine = maxNumLines - areaLines;
		}
	}
	// the least width of a pane: its line numbers and one character (see Editor::setMaxCharactersPerString())
	auto leastWidth = [&](int pane) { return ((float)editors[pane].getNumDigitsOfLineCount() + 2.5f) * cellWidth + 0.01f; };
	const int leastLines = 2;
	// splits a size (in pixels, or in lines) among items, the one at full getting all but the least of the others, or equally
	auto splitWidths = [&](const std::vector<int>& items, int full, const std::vector<float>& least) {
		std::vector<float> sizes(items.size(), areaWidth / (float)std::max<size_t>(1, items.size()));
		for (size_t i = 0; i < items.size(); i++) {
			if (items[i] != full) continue;
			float rest = 0;
			for (size_t j = 0; j < items.size(); j++) if (j != i) { sizes[j] = least[j]; rest += least[j]; }
			sizes[i] = std::max(least[i], areaWidth - rest);
		}
		return sizes;
	};
	auto splitLines = [&](size_t count, int fullIndex) {
		std::vector<int> lines(count, areaLines / (int)std::max<size_t>(1, count));
		int extra = areaLines - lines[0] * (int)count;
		for (int i = 0; i < extra; i++) lines[i % count]++;
		if (fullIndex >= 0) {
			for (size_t j = 0; j < count; j++) lines[j] = leastLines;
			lines[fullIndex] = std::max(leastLines, areaLines - leastLines * (int)(count - 1));
		}
		return lines;
	};
	// the panes of every group, by their keys
	std::vector<std::vector<int>> groups;
	int key = 0;
	for (const auto& group : numPanes) {
		groups.push_back({});
		for (int i = 0; i < group.second; i++) groups.back().push_back(key++);
	}
	auto groupOf = [&](int pane) {
		for (size_t g = 0; g < groups.size(); g++) for (int p : groups[g]) if (p == pane) return (int)g;
		return -1;
	};
	std::map<int, float> x, width, y;
	std::map<int, int> lines;
	// the panes beside the one that has all the width, which are narrowed to their line numbers and first character
	std::set<int> narrowed;
	int fullWidthGroup = groupOf(maximizedWidthPane);
	if (paneSplitOrientation == 0) {
		// rows: the heights of the rows, then the widths of the panes of every row
		std::vector<int> rowLines = splitLines(groups.size(), groupOf(maximizedHeightPane));
		int line = firstLine;
		for (size_t g = 0; g < groups.size(); g++) {
			std::vector<float> least;
			for (int p : groups[g]) least.push_back(leastWidth(p));
			std::vector<float> widths = splitWidths(groups[g], maximizedWidthPane, least);
			float left = areaX;
			for (size_t i = 0; i < groups[g].size(); i++) {
				int p = groups[g][i];
				if ((int)g == fullWidthGroup && p != maximizedWidthPane) narrowed.insert(p);
				x[p] = left;
				width[p] = widths[i];
				y[p] = (float)line * cellHeight;
				lines[p] = rowLines[g];
				left += widths[i];
			}
			line += rowLines[g];
		}
	}
	else {
		// columns: the widths of the columns (the least of a column is the least of its widest pane), then the heights of their panes
		std::vector<int> columns;
		std::vector<float> least;
		for (size_t g = 0; g < groups.size(); g++) {
			columns.push_back((int)g);
			float widest = 0;
			for (int p : groups[g]) widest = std::max(widest, leastWidth(p));
			least.push_back(widest);
		}
		std::vector<float> widths = splitWidths(columns, groupOf(maximizedWidthPane), least);
		float left = areaX;
		for (size_t g = 0; g < groups.size(); g++) {
			int full = -1;
			for (size_t i = 0; i < groups[g].size(); i++) if (groups[g][i] == maximizedHeightPane) full = (int)i;
			std::vector<int> paneLines = splitLines(groups[g].size(), full);
			int line = firstLine;
			for (size_t i = 0; i < groups[g].size(); i++) {
				int p = groups[g][i];
				if (fullWidthGroup >= 0 && (int)g != fullWidthGroup) narrowed.insert(p);
				x[p] = left;
				width[p] = widths[g];
				y[p] = (float)line * cellHeight;
				lines[p] = paneLines[i];
				line += paneLines[i];
			}
			left += widths[g];
		}
	}
	for (auto& editor : editors) {
		int p = editor.first;
		if (!x.count(p)) continue;
		// narrowed to its line numbers and its first character
		editor.second.setNarrow(narrowed.count(p) > 0);
		editor.second.setFrameXOffset(x[p]);
		editor.second.setFrameWidth(width[p]);
		editor.second.setFrameYOffset(y[p]);
		editor.second.setFrameHeight((float)lines[p] * cellHeight);
		editor.second.setMaxNumLines(lines[p]);
		editor.second.setMaxCharactersPerString();
	}
}

//--------------------------------------------------------------
void Workspace::layout()
{
	WorkspaceHost::Metrics m = host.workspaceMetrics();
	WorkspaceHost::ScorePlacement score = host.scorePlacement();
	// this is the minimum height of the area below the panes, used to calculate the size of the panes
	// MINTRACEBACKLINES lines of the current font, with their baselines one and two lines below the panes (see fillBelowArea())
	// and the part of the last line below its baseline, as low as the cursor reaches (0.15 of a line, see fillBelowArea())
	// the panes get a whole number of lines in the rest of the window, so the area below them is at least this high
	belowBase = m.height - (m.cellHeight * ((float)MINTRACEBACKLINES + 0.15f));
	// get the width and height for each pane
	// initializing 0 to avoid warning messages during compilation
	float paneWidth = 0, paneHeight = 0;
	// we compute the maximum number of lines for a pane with the height of the window
	int maxNumLines = belowBase / m.cellHeight;
	// we need an even number of lines so that more than one panes in a column can halve this number
	if (maxNumLines % 2) {
		if (maxNumLines > 1) maxNumLines--;
		else maxNumLines++;
	}
	// a pane is narrowed only by a pane that has all the width (see layoutMaximized()), so it is wide again otherwise
	bool maximizedLayout = (maximizedWidthPane >= 0 || maximizedHeightPane >= 0) && editors.size() > 1;
	if (!maximizedLayout) for (auto& editor : editors) editor.second.setNarrow(false);
	// a maximized pane (Ctrl+w | or _) has a layout of its own, in the part of the window the score leaves
	if (maximizedLayout) {
		layoutMaximized(m.cellWidth, m.cellHeight, m.width, maxNumLines);
		belowBase = (float)maxNumLines * m.cellHeight;
		belowTop = belowBase;
		statusGaps.clear();
		paneBase.clear();
		tracebackNumLinesShown = shellNumLinesShown = -1;
		return;
	}
	// depending on the orientation, we must first create either the height or the width of the editors
	if (paneSplitOrientation == 0) {
		paneHeight = ((float)maxNumLines * m.cellHeight) / (float)numPanes.size();
	}
	else {
		paneWidth = m.width / (float)numPanes.size();
	}
	int paneNdx = 0;
	for (std::map<int, int>::iterator it = numPanes.begin(); it != numPanes.end(); ++it) {
		// each row sets the number of lines for its panes according to the number of rows (it->first) for paneSplitOrientation == 0
		// or number of columns (it->second) for paneSplitOrientation == 1
		bool calcAdditionalLines = true;
		int numLinesDivisor = 1;
		int widthDivisor = 1;
		// if we are showing the score and we have only one pane or two panes
		if (score.visible && ((numPanes.size() == 1 && numPanes[0] == 1) || (numPanes.size() == 2 && (numPanes[0] == 1 && numPanes[1] == 1)))) {
			if (numPanes.size() == 1) {
				if (score.orientation == 0) {
					widthDivisor = 2;
				}
				else {
					numLinesDivisor = 2;
				}
			}
			else {
				if (paneSplitOrientation == 1) {
					if (score.orientation == 1) {
						numLinesDivisor = 2;
						widthDivisor = it->second;
					}
					else {
						numLinesDivisor = it->second;
						widthDivisor = 2;
					}
				}
				else {
					if (score.orientation == 0) {
						numLinesDivisor = widthDivisor = 2;
					}
					else {
						numLinesDivisor = 2;
						widthDivisor = it->second;
					}
				}
			}
			calcAdditionalLines = false;
		}
		else {
			numLinesDivisor = paneSplitOrientation == 0 ? (int)numPanes.size() : it->second;
			widthDivisor = it->second;
		}
		int numLines = maxNumLines / (numLinesDivisor > 0 ? numLinesDivisor : 1);
		int additionalLines = 0;
		int numLinesMultiplier = paneSplitOrientation == 0 ? (int)numPanes.size() : it->second;
		if (calcAdditionalLines && numLines * numLinesMultiplier != maxNumLines) {
			additionalLines = maxNumLines - (numLines * numLinesMultiplier);
		}
		if (paneSplitOrientation == 0) {
			paneWidth = m.width / widthDivisor;
			for (int col = 0; col < it->second; col++) {
				editors[paneNdx].setFrameWidth(paneWidth);
				editors[paneNdx].setFrameXOffset(paneWidth * (float)col);
				editors[paneNdx].setFrameHeight(paneHeight);
				editors[paneNdx].setFrameYOffset(paneHeight * (float)(it->first));
				editors[paneNdx].setMaxNumLines(numLines);
				editors[paneNdx].setMaxCharactersPerString();
				paneNdx++;
			}
		}
		else {
			float paneYOffset = 0;
			float prevHeight = 0;
			for (int col = 0; col < it->second; col++) {
				if (col < additionalLines) paneHeight = (numLines + 1) * m.cellHeight;
				else paneHeight = numLines * m.cellHeight;
				paneYOffset += prevHeight;
				prevHeight = paneHeight;
				editors[paneNdx].setFrameHeight(paneHeight);
				editors[paneNdx].setFrameYOffset(paneYOffset);
				editors[paneNdx].setFrameWidth(paneWidth);
				editors[paneNdx].setFrameXOffset(paneWidth * (float)it->first);
				if (!col) editors[paneNdx].setMaxNumLines(numLines+additionalLines);
				else editors[paneNdx].setMaxNumLines(numLines);
				editors[paneNdx].setMaxCharactersPerString();
				paneNdx++;
			}
		}
	}
	// once all the editors have their dimensions and coordinates set
	// we correct the position of the area below them so that there is no gap
	// between the last line of an editor and that area
	belowBase = (float)maxNumLines * m.cellHeight;
	belowTop = belowBase;
	// the panes the score covers in part, when the layout above doesn't arrange them around it (one pane, or two)
	bool arranged = ((numPanes.size() == 1 && numPanes[0] == 1) || (numPanes.size() == 2 && numPanes[0] == 1 && numPanes[1] == 1));
	statusGaps.clear();
	if (score.visible && !arranged) fitPanesToScore(score, m.cellWidth, m.cellHeight);
	// the panes have a new layout, which the shell makes shorter again if it needs to (see layoutPanesForShell())
	paneBase.clear();
	// the area below the panes is reset, so its size is calculated again in fillBelowArea()
	// for the lines that are shown in it, which are broken again to fit the width of the window (e.g. after it is resized)
	tracebackNumLinesShown = shellNumLinesShown = -1;
}

//--------------------------------------------------------------
void Workspace::fitPanesToScore(const WorkspaceHost::ScorePlacement& score, float cellWidth, float cellHeight)
{
	if (score.width <= 0 || score.height <= 0 || cellHeight <= 0) return;
	float scoreRight = score.x + score.width, scoreBottom = score.y + score.height;
	for (auto& editor : editors) {
		Editor& pane = editor.second;
		float left = pane.getFrameXOffset(), top = pane.getFrameYOffset();
		float right = left + pane.getFrameWidth();
		int numLines = pane.getMaxNumLinesReset();
		float bottom = top + ((float)numLines * cellHeight);
		// a pane the score doesn't reach
		if (score.x >= right - 1 || scoreRight <= left + 1 || score.y >= bottom - 1 || scoreBottom <= top + 1) continue;
		if (score.orientation == 1) {
			// the score is above or below all the width of the pane, so the pane keeps its whole lines above or below it
			// (with its status line), and a pane the score leaves less than a line of text and the status line to stays as it is
			// it is covered, as with two rows of panes, where the score covers one of them
			if (score.y <= top + 1) {
				int skipped = (int)std::ceil(((scoreBottom - top) / cellHeight) - 0.001f);
				if (numLines - skipped < 2) continue;
				pane.setFrameYOffset(top + ((float)skipped * cellHeight));
				pane.setFrameHeight((float)(numLines - skipped) * cellHeight);
				pane.setMaxNumLines(numLines - skipped);
			}
			else {
				int kept = (int)std::floor(((score.y - top) / cellHeight) + 0.001f);
				if (kept < 2) continue;
				// a pane at the bottom of its column leaves its place in the bottom row
				if (bottom >= belowBase - 1) statusGaps.push_back({left, right - left});
				pane.setFrameHeight((float)kept * cellHeight);
				pane.setMaxNumLines(kept);
			}
		}
		else {
			// the score is beside the pane, so the pane keeps the part on the other side, if it is at least two characters wide
			float minWidth = cellWidth * 2;
			if (score.x <= left + 1) {
				if (right - scoreRight < minWidth) continue;
				pane.setFrameXOffset(scoreRight);
				pane.setFrameWidth(right - scoreRight);
			}
			else {
				if (score.x - left < minWidth) continue;
				pane.setFrameWidth(score.x - left);
			}
		}
		pane.setMaxCharactersPerString();
	}
}

//--------------------------------------------------------------
float Workspace::panesBottom()
{
	float bottom = -1;
	float cellHeight = host.workspaceMetrics().cellHeight;
	for (auto& editor : editors) {
		Editor& pane = editor.second;
		// the panes at the bottom of their column, whose frames reach the area below the panes
		if (pane.getFrameYOffset() + pane.getFrameHeight() < belowBase - 1) continue;
		bottom = std::max(bottom, pane.getFrameYOffset() + ((float)(pane.getMaxNumLines() + 1) * cellHeight));
	}
	return (bottom < 0 ? belowTop : std::min(bottom, belowTop));
}

//--------------------------------------------------------------
void Workspace::setPanesRowsAndCols()
{
	int key = 0;
	for (const auto& row : numPanes) {
		for (int col = 0; col < row.second; col++) {
			auto editIt = editors.find(key++);
			if (editIt == editors.end()) continue;
			editIt->second.setPaneRow(row.first);
			editIt->second.setPaneCol(col);
		}
	}
}

//--------------------------------------------------------------
void Workspace::moveToPane(int direction)
{
	Editor& current = editors[session.whichPane];
	float left = current.getFrameXOffset();
	float right = left + current.getFrameWidth();
	float top = current.getFrameYOffset();
	float bottom = top + current.getFrameHeight();
	// the position of the cursor, so that of more panes in a direction, the one next to the cursor is chosen, as in Vim
	float cursorX = current.getCursorScreenX();
	float cursorY = current.getCursorScreenY();
	const float tolerance = 2;
	int best = -1;
	float bestDistance = FLT_MAX;
	bool bestByCursor = false;
	for (auto& editor : editors) {
		if (editor.first == session.whichPane) continue;
		Editor& other = editor.second;
		float oLeft = other.getFrameXOffset();
		float oRight = oLeft + other.getFrameWidth();
		float oTop = other.getFrameYOffset();
		float oBottom = oTop + other.getFrameHeight();
		// the pane must be on that side of the active one, and overlap with it on the other axis
		float distance;
		bool overlaps, byCursor;
		switch (direction) {
			case 0:
				if (oRight > left + tolerance) continue;
				distance = left - oRight;
				overlaps = (oTop < bottom && oBottom > top);
				byCursor = (cursorY >= oTop && cursorY < oBottom);
				break;
			case 1:
				if (oTop < bottom - tolerance) continue;
				distance = oTop - bottom;
				overlaps = (oLeft < right && oRight > left);
				byCursor = (cursorX >= oLeft && cursorX < oRight);
				break;
			case 2:
				if (oBottom > top + tolerance) continue;
				distance = top - oBottom;
				overlaps = (oLeft < right && oRight > left);
				byCursor = (cursorX >= oLeft && cursorX < oRight);
				break;
			default:
				if (oLeft < right - tolerance) continue;
				distance = oLeft - right;
				overlaps = (oTop < bottom && oBottom > top);
				byCursor = (cursorY >= oTop && cursorY < oBottom);
				break;
		}
		if (!overlaps) continue;
		// the closest pane, and of panes equally close, the one by the cursor
		if (distance < bestDistance - tolerance || (std::abs(distance - bestDistance) <= tolerance && byCursor && !bestByCursor)) {
			best = editor.first;
			bestDistance = distance;
			bestByCursor = byCursor;
		}
	}
	if (best >= 0) {
		setActivePane(best);
		host.revealActivePane();
	}
}

//--------------------------------------------------------------
void Workspace::setActivePane(int activePane)
{
	editors[session.whichPane].setActivity(false);
	// set all hot keys to false
	editors[session.whichPane].setShiftPressed(false);
	editors[session.whichPane].setCtrlPressed(false);
	editors[session.whichPane].setAltPressed(false);
	if (editors[session.whichPane].highlightManyChars) editors[session.whichPane].highlightManyChars = false;
	session.whichPane = activePane;
	editors[session.whichPane].setActivity(true);
	// the pane that becomes active has the modifier keys that are held now, as the front end keeps them, also when it makes another pane
	// active by itself (e.g. swapScorePosition() while the font size changes with Ctrl held)
	editors[session.whichPane].setShiftPressed(shiftPressed);
	editors[session.whichPane].setCtrlPressed(ctrlPressed);
	editors[session.whichPane].setAltPressed(altPressed);
}

//--------------------------------------------------------------
// the first split sets whether rows of panes are stacked (paneSplitOrientation 0, after Ctrl+Shift+H) or columns are put side by side (1)
// a split in the other direction adds a new row (or column) after the one of the active pane
void Workspace::addPane(bool sideBySide)
{
	// a new pane makes all the panes equal again, as in Vim
	maximizedWidthPane = maximizedHeightPane = -1;
	bool firstAddition = (editors.size() == 1);
	if (firstAddition) {
		if (sideBySide) paneSplitOrientation = 1;
		else paneSplitOrientation = 0;
	}
	int paneRowWithCursor = editors[session.whichPane].getPaneRow();
	bool sameRow = ((paneSplitOrientation == 0 && sideBySide) || (paneSplitOrientation == 1 && !sideBySide));
	// the key of the new pane, right after the active pane in its row, or after the last pane of its row, at the start of a new row
	int newKey;
	if (sameRow) {
		newKey = session.whichPane + 1;
		numPanes[paneRowWithCursor]++;
	}
	else {
		newKey = 0;
		std::map<int, int> rows;
		int rowNdx = 0;
		for (const auto& row : numPanes) {
			rows[rowNdx++] = row.second;
			if (row.first <= paneRowWithCursor) newKey += row.second;
			if (row.first == paneRowWithCursor) rows[rowNdx++] = 1;
		}
		numPanes = rows;
	}
	// the panes from the key of the new one on move one key up, starting from the last one
	for (int k = editors.rbegin()->first; k >= newKey; k--) {
		auto nodeHolder = editors.extract(k);
		if (nodeHolder.empty()) continue;
		nodeHolder.key() = k + 1;
		editors.insert(std::move(nodeHolder));
		editors[k+1].setID(k+1);
	}
	editors[newKey] = Editor();
	editors[newKey].setID(newKey);
	// the font of the new editor, without laying out the panes yet
	host.applyFont(false, false);
	setPanesRowsAndCols();
	editors[session.whichPane].setActivity(false);
	// release the Ctrl key from the previous pane before moving to the new one
	editors[session.whichPane].setCtrlPressed(false);
	// for safety, set also the shift and alt keys to released
	editors[session.whichPane].setShiftPressed(false);
	editors[session.whichPane].setAltPressed(false);
	session.whichPane = newKey;
	editors[session.whichPane].setActivity(true);
	// the new pane has the modifier keys that are held now (e.g. Ctrl, after Ctrl+Shift+V)
	editors[session.whichPane].setShiftPressed(shiftPressed);
	editors[session.whichPane].setCtrlPressed(ctrlPressed);
	editors[session.whichPane].setAltPressed(altPressed);
	// if we add a second pane with the score visible
	// if the panes are split vertically and the score is also vertical (opposite values)
	// or both are horizontal
	// we need to swap the position of the score so the new pane becomes visible
	WorkspaceHost::ScorePlacement score = host.scorePlacement();
	if (firstAddition && (score.visible && paneSplitOrientation != score.orientation)) {
		// the panes are laid out first, as swapScorePosition() places the score by them (e.g. with two rows of panes
		// and the score below or above them, it covers the row the active pane isn't in), and lays them out only if the score
		// changes orientation, which it doesn't here
		layout();
		// swap the score position without changing its orientation
		host.swapScorePosition(score.orientation);
		// with two panes side by side and the score beside them, the panes are laid out again for the side the score has moved to
		if (paneSplitOrientation == 1) {
			layout();
		}
	}
	else {
		layout();
	}
}

//--------------------------------------------------------------
// after removing a pane the keys of the panes after it go down by one, a row that is left empty is removed
// and the row and column of every pane are set again from the layout
void Workspace::removePane()
{
	maximizedWidthPane = maximizedHeightPane = -1;
	if (editors.size() <= 1) {
		requestQuit();
		return;
	}
	int paneRowWithCursor = editors[session.whichPane].getPaneRow();
	int lastKey = editors.rbegin()->first;
	bool isLastPane = (lastKey == session.whichPane);
	editors.erase(session.whichPane);
	// the panes after the removed one move one key down
	for (int key = session.whichPane + 1; key <= lastKey; key++) {
		auto nodeHolder = editors.extract(key);
		if (nodeHolder.empty()) continue;
		nodeHolder.key() = key - 1;
		editors.insert(std::move(nodeHolder));
		editors[key-1].setID(key-1);
	}
	// the row of the removed pane has one pane less, and if it is left empty it is removed, and the rows after it move one row up
	numPanes[paneRowWithCursor]--;
	if (numPanes[paneRowWithCursor] <= 0) {
		std::map<int, int> rows;
		int rowNdx = 0;
		for (const auto& row : numPanes) {
			if (row.second > 0) rows[rowNdx++] = row.second;
		}
		numPanes = rows;
	}
	setPanesRowsAndCols();
	// if we deleted the last pane we must decrement the pane index
	// otherwise it stays as it is, and the next pane becomes active
	if (isLastPane) session.whichPane--;
	if (session.whichPane < 0) session.whichPane = 0;
	if (session.whichPane > editors.rbegin()->first) session.whichPane = editors.rbegin()->first;
	editors[session.whichPane].setActivity(true);
	// if we're left with one pane only, reset paneSplitOrientation
	// (with more panes in one row or column the orientation stays, as it sets whether they are side by side or one above the other)
	if (editors.size() == 1) {
		paneSplitOrientation = 0;
		WorkspaceHost::ScorePlacement score = host.scorePlacement();
		if (score.atStart) {
			host.swapScorePosition(score.orientation);
		}
	}
	host.applyFont(true, true);
}

//--------------------------------------------------------------
void Workspace::closePane(int pane)
{
	if (editors.find(pane) == editors.end()) return;
	// the last pane is not closed, it gets an empty file, as LiveLily always has a pane
	if (editors.size() <= 1) {
		editors[pane].terminal.reset();
		editors[pane].newFile();
		return;
	}
	int active = session.whichPane;
	editors[active].setActivity(false);
	session.whichPane = pane;
	removePane();
	// removePane() makes the pane after the closed one active, which is the pane that was active, one key down if it was after it
	editors[session.whichPane].setActivity(false);
	if (active > pane) active--;
	else if (active == pane) active = std::min(pane, editors.rbegin()->first);
	session.whichPane = active;
	editors[session.whichPane].setActivity(true);
}

//--------------------------------------------------------------
bool Workspace::openTerminal(bool sideBySide, std::string& error)
{
	addPane(sideBySide);
	if (!editors[session.whichPane].startTerminal(error)) {
		removePane();
		return false;
	}
	return true;
}

//--------------------------------------------------------------
int Workspace::paneAt(float x, float y)
{
	for (auto& editor : editors) {
		if (editor.second.containsPoint(x, y)) return editor.first;
	}
	return -1;
}

//--------------------------------------------------------------
void Workspace::mousePressed(float x, float y)
{
	mousePane = -1;
	mouseDragging = false;
	// not while asking a question, or while a command is typed in the shell
	if (quitPromptState > 0 || editors[session.whichPane].isTypingShell()) return;
	int pane = paneAt(x, y);
	if (pane < 0) return;
	if (pane != session.whichPane) setActivePane(pane);
	mousePane = pane;
	mousePressX = x;
	mousePressY = y;
	Editor& editor = editors[pane];
	int row, col;
	editor.cellAt(x, y, row, col);
	if (editor.isTerminal()) {
		// a terminal that takes the keys stays so, and in the copy mode, the cursor moves to the point
		if (!editor.terminalTakesKeys) editor.getTerminal()->copyCursorAt(row, col);
		return;
	}
	// a click ends a selection, and moves the cursor
	if (editor.getVisualMode()) editor.setVisualMode(false);
	editor.highlightManyChars = false;
	editor.moveCursorToCell(row, col);
}

//--------------------------------------------------------------
void Workspace::mouseDragged(float x, float y)
{
	if (mousePane < 0 || editors.find(mousePane) == editors.end() || mousePane != session.whichPane) return;
	Editor& editor = editors[mousePane];
	int row, col;
	editor.cellAt(x, y, row, col);
	if (editor.isTerminal()) {
		Terminal* terminal = editor.getTerminal();
		if (!mouseDragging) {
			// dragging in a terminal starts its copy mode, with a selection from where the mouse was pressed
			if (editor.terminalTakesKeys) {
				editor.terminalTakesKeys = false;
				terminal->enterCopyMode();
			}
			int pressRow, pressCol;
			editor.cellAt(mousePressX, mousePressY, pressRow, pressCol);
			terminal->copyCursorAt(pressRow, pressCol);
			terminal->startSelection();
		}
		terminal->copyCursorAt(row, col);
	}
	else {
		// dragging selects characters from where the mouse was pressed (where the cursor went), in visual mode from normal mode
		// and in insert mode, as with Shift and the arrows, from insert mode (see Editor::startMouseSelection())
		if (!mouseDragging) editor.startMouseSelection();
		editor.moveCursorToCell(row, col);
		editor.extendMouseSelection();
	}
	mouseDragging = true;
}

//--------------------------------------------------------------
void Workspace::mouseReleased(float, float)
{
	// a selection stays, to be copied with y, as in Neovim
	mousePane = -1;
	mouseDragging = false;
}

//--------------------------------------------------------------
void Workspace::mouseWheel(float x, float y, int lines)
{
	int pane = paneAt(x, y);
	if (pane < 0 || lines == 0) return;
	Editor& editor = editors[pane];
	if (editor.isTerminal()) editor.getTerminal()->scroll(lines);
	else editor.scrollLines(lines);
}

//--------------------------------------------------------------
void Workspace::typeInPane(int pane, const std::string& text)
{
	std::lock_guard<std::mutex> lock(pendingTypingMutex);
	pendingTyping.push_back({pane, text, ""});
}

//--------------------------------------------------------------
void Workspace::setModeInPane(int pane, const std::string& mode)
{
	std::lock_guard<std::mutex> lock(pendingTypingMutex);
	pendingTyping.push_back({pane, "", mode});
}

//--------------------------------------------------------------
std::string Workspace::runInPane(int pane, bool move)
{
	// code that \editor.run runs can't run \editor.run, as the code at the cursor (e.g. the line of \editor.run) would run again and again
	if (runningFromQueue) return "\\editor.run can't run in the code it runs, which would run again and again";
	std::lock_guard<std::mutex> lock(pendingTypingMutex);
	PendingInput item{pane, "", ""};
	item.run = (move ? 2 : 1);
	pendingTyping.push_back(item);
	return "";
}

//--------------------------------------------------------------
int Workspace::focusedPane()
{
	// the pane whose editor has the keys, which is the pane of the code that runs, unless the code runs for another pane (e.g. the lines
	// of \after, see Workspace::runScheduledLines())
	for (auto& editor : editors) {
		if (editor.second.isActive()) return editor.first;
	}
	return session.whichPane;
}

//--------------------------------------------------------------
void Workspace::focusPaneLater(int pane)
{
	// in the order of the text typed and the code run before it, once the line that asks it has run (see updateTyping())
	std::lock_guard<std::mutex> lock(pendingTypingMutex);
	PendingInput item{pane, "", ""};
	item.focus = true;
	pendingTyping.push_back(item);
}

//--------------------------------------------------------------
void Workspace::updateTyping()
{
	std::vector<PendingInput> waiting;
	{
		std::lock_guard<std::mutex> lock(pendingTypingMutex);
		if (pendingTyping.empty()) return;
		waiting.swap(pendingTyping);
	}
	// the text is typed once no modifier key is held (as the keyboard has them, which the workspace keeps, see executeKeyPressed())
	// and waits otherwise, in the order it came (a pane that has been closed meanwhile drops its text)
	if (ctrlPressed || shiftPressed || altPressed) {
		std::lock_guard<std::mutex> lock(pendingTypingMutex);
		waiting.insert(waiting.end(), pendingTyping.begin(), pendingTyping.end());
		pendingTyping.swap(waiting);
		return;
	}
	for (const PendingInput& item : waiting) {
		if (editors.find(item.pane) == editors.end()) continue;
		if (item.focus) {
			if (item.pane != session.whichPane) setActivePane(item.pane);
			continue;
		}
		if (!item.mode.empty()) {
			setModeOfPane(item.pane, item.mode);
			continue;
		}
		// the code at the cursor runs, as the keys run it: Ctrl (or Shift, which also moves the cursor after it) held with Return
		if (item.run > 0) {
			int modifier = (item.run == 2 ? Key::shift : Key::control);
			runningFromQueue = true;
			keyPressedInPane(modifier, item.pane);
			keyPressedInPane(Key::enter, item.pane);
			keyReleasedInPane(Key::enter, item.pane);
			keyReleasedInPane(modifier, item.pane);
			runningFromQueue = false;
			continue;
		}
		// every character is a key pressed and released in the pane, in this frame, as if it were typed on the keyboard
		// so it does what the key does in the mode of the pane (e.g. i in normal mode goes to insert mode)
		// a new line is Return and a tab is Tab
		// brackets and quotes are typed as they are, without closing them automatically (see \editor.autobrackets), as the text has them
		Editor& editor = editors[item.pane];
		bool autobrackets = editor.autobracketsOn();
		editor.setAutocomplete(false);
		auto press = [&](int key) {
			keyPressedInPane(key, item.pane);
			keyReleasedInPane(key, item.pane);
		};
		const std::string& text = item.text;
		for (size_t i = 0; i < text.size(); i++) {
			unsigned char c = (unsigned char)text[i];
			press(c == '\n' ? Key::enter : (c == '\t' ? Key::tab : (int)c));
			// in insert mode, Return indents the new line as the line before it (see Editor), so the tabs of the line of the text are
			// typed only as many as it has more than that, and a line with fewer (e.g. a closing curly bracket) deletes the ones it
			// doesn't have, with backspace, so the lines are indented as the text has them
			if (c == '\n' && editor.modeName() == "insert") {
				size_t tabs = 0;
				while (i + 1 + tabs < text.size() && text[i + 1 + tabs] == '\t') tabs++;
				// (the editor indents with spaces, TABSIZE of them for a tab)
				size_t indented = (size_t)editor.getNumTabsInStr(editor.allLines[editor.cursorLineIndex].str);
				for (size_t t = indented; t < tabs; t++) press(Key::tab);
				for (size_t t = tabs; t < indented; t++) press(Key::backspace);
				i += tabs;
			}
		}
		editor.setAutocomplete(autobrackets);
	}
}

//--------------------------------------------------------------
void Workspace::setModeOfPane(int pane, const std::string& mode)
{
	Editor& editor = editors[pane];
	// a terminal pane that takes the keys gives them to its terminal, so its mode isn't set
	if (editor.isTerminal() && editor.terminalTakesKeys) return;
	std::string current = editor.modeName();
	if (current == mode) return;
	auto press = [&](int key) {
		keyPressedInPane(key, pane);
		keyReleasedInPane(key, pane);
	};
	// as the keyboard sets it: Esc to normal mode (from insert mode it moves the cursor back by one, as in Vim), and then the key
	// of the mode, so a pane in the mode already stays as it is
	if (current != "normal") press(Key::escape);
	if (mode == "insert") press('i');
	else if (mode == "visual") press('v');
	else if (mode == "visualline") press('V');
	else if (mode == "visualblock") {
		keyPressedInPane(Key::control, pane);
		press('v');
		keyReleasedInPane(Key::control, pane);
	}
}

//--------------------------------------------------------------
void Workspace::updateTerminals()
{
	std::vector<int> ended;
	for (auto& editor : editors) {
		Terminal* terminal = editor.second.getTerminal();
		if (terminal == nullptr) continue;
		terminal->update();
		if (terminal->hasExited()) ended.push_back(editor.first);
	}
	// from the last one, as closing a pane moves the keys of the panes after it
	for (auto it = ended.rbegin(); it != ended.rend(); ++it) closePane(*it);
}

//--------------------------------------------------------------
int Workspace::layoutPanesForShell(int wanted)
{
	float cellHeight = host.workspaceMetrics().cellHeight;
	int extra = wanted - MINTRACEBACKLINES;
	if (extra <= 0) {
		restorePaneLayout();
		return MINTRACEBACKLINES;
	}
	// the layout of the panes before they are made shorter, which is stored once, so that it can be given back (see restorePaneLayout())
	if (paneBase.empty()) {
		for (auto& editor : editors) {
			paneBase[editor.first] = {editor.second.getMaxNumLinesReset(), editor.second.getFrameYOffset(), editor.second.getFrameHeight()};
		}
	}
	// the panes are in columns of rows, which all reach the area below the panes
	// with split orientation 0 there is one column, with the rows of numPanes, and the panes of each row side by side
	// with split orientation 1, every item of numPanes is a column, with one pane in each of its rows
	// (the pane indexes follow the same order as in layout())
	std::vector<std::vector<std::vector<int>>> columns;
	int paneNdx = 0;
	if (paneSplitOrientation == 0) {
		columns.resize(1);
		for (const auto& row : numPanes) {
			std::vector<int> panes;
			for (int i = 0; i < row.second; i++) panes.push_back(paneNdx++);
			columns[0].push_back(panes);
		}
	}
	else {
		for (const auto& column : numPanes) {
			std::vector<std::vector<int>> rows;
			for (int i = 0; i < column.second; i++) rows.push_back({paneNdx++});
			columns.push_back(rows);
		}
	}
	const int minRowLines = 2; // one line of text and the line with the file name
	auto rowLines = [this](const std::vector<int>& row) {
		auto it = paneBase.find(row.front());
		return (it != paneBase.end() ? it->second.lines : minRowLines);
	};
	// the most lines the shell can get is what the column that can give the fewest lines can give
	for (const auto& column : columns) {
		int canGive = 0;
		for (const auto& row : column) canGive += std::max(0, rowLines(row) - minRowLines);
		extra = std::min(extra, canGive);
	}
	for (const auto& column : columns) {
		int numRows = (int)column.size();
		// the row of the active pane, if it is in this column
		int activeRow = -1;
		for (int r = 0; r < numRows; r++) {
			if (std::find(column[r].begin(), column[r].end(), session.whichPane) != column[r].end()) activeRow = r;
		}
		// the rows give lines from the bottom up, and the row of the active pane last
		std::vector<int> order;
		for (int r = numRows - 1; r >= 0; r--) {
			if (r != activeRow) order.push_back(r);
		}
		if (activeRow >= 0) order.push_back(activeRow);
		std::vector<int> taken(numRows, 0);
		int left = extra;
		for (int r : order) {
			taken[r] = std::min(left, std::max(0, rowLines(column[r]) - minRowLines));
			left -= taken[r];
		}
		// every row moves up by the lines the rows above it gave
		int above = 0;
		for (int r = 0; r < numRows; r++) {
			for (int pane : column[r]) {
				auto baseIt = paneBase.find(pane);
				if (baseIt == paneBase.end()) continue;
				if (taken[r] > 0) editors[pane].offsetMaxNumLines(-taken[r]);
				else editors[pane].resetMaxNumLines();
				editors[pane].setFrameYOffset(baseIt->second.y - (above * cellHeight));
				editors[pane].setFrameHeight(baseIt->second.height - (taken[r] * cellHeight));
			}
			above += taken[r];
		}
	}
	return MINTRACEBACKLINES + extra;
}

//--------------------------------------------------------------
void Workspace::restorePaneLayout()
{
	for (const auto& base : paneBase) {
		auto it = editors.find(base.first);
		if (it == editors.end()) continue;
		it->second.resetMaxNumLines();
		it->second.setFrameYOffset(base.second.y);
		it->second.setFrameHeight(base.second.height);
	}
	paneBase.clear();
}
