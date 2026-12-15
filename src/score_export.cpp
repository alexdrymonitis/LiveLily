#include "score_export.h"
#include "utils.h"
#include <zlib.h>
#include <cstdint>
#include <fstream>

//--------------------------------------------------------------
// little-endian numbers of a zip archive
static void zipPut16(std::string& out, uint32_t value)
{
	out += (char)(value & 0xff);
	out += (char)((value >> 8) & 0xff);
}

static void zipPut32(std::string& out, uint32_t value)
{
	zipPut16(out, value & 0xffff);
	zipPut16(out, (value >> 16) & 0xffff);
}

//--------------------------------------------------------------
std::string zipArchive(const std::vector<std::pair<std::string, std::string>>& files, std::string& error)
{
	// every file has a local header with its data, and the central directory at the end lists them all (see MusicXMLLoader, which
	// reads them); the first file (the mimetype of a .mxl) is stored as it is, as the format asks, and the others are deflated
	std::string archive, directory;
	for (size_t n = 0; n < files.size(); n++) {
		const std::string& name = files[n].first;
		const std::string& content = files[n].second;
		uint32_t crc = (uint32_t)crc32(0L, (const Bytef*)content.data(), (uInt)content.size());
		bool deflated = (n > 0);
		std::string data;
		if (deflated) {
			// raw deflate (negative window bits), without the zlib header, as a zip archive has it
			z_stream stream = {};
			if (deflateInit2(&stream, Z_BEST_COMPRESSION, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY) != Z_OK) {
				error = "could not compress " + name;
				return "";
			}
			data.resize(deflateBound(&stream, (uLong)content.size()));
			stream.next_in = (Bytef*)content.data();
			stream.avail_in = (uInt)content.size();
			stream.next_out = (Bytef*)&data[0];
			stream.avail_out = (uInt)data.size();
			int result = deflate(&stream, Z_FINISH);
			data.resize(stream.total_out);
			deflateEnd(&stream);
			if (result != Z_STREAM_END) {
				error = "could not compress " + name;
				return "";
			}
		}
		else {
			data = content;
		}
		uint32_t offset = (uint32_t)archive.size();
		uint16_t method = (deflated ? 8 : 0);
		// the local header
		zipPut32(archive, 0x04034b50);
		zipPut16(archive, 20); // the version needed to extract it
		zipPut16(archive, 0);  // flags
		zipPut16(archive, method);
		zipPut16(archive, 0);  // time
		zipPut16(archive, 0x21); // date (1980-01-01)
		zipPut32(archive, crc);
		zipPut32(archive, (uint32_t)data.size());
		zipPut32(archive, (uint32_t)content.size());
		zipPut16(archive, (uint32_t)name.size());
		zipPut16(archive, 0);  // extra field
		archive += name;
		archive += data;
		// its entry in the central directory
		zipPut32(directory, 0x02014b50);
		zipPut16(directory, 20); // made by
		zipPut16(directory, 20); // needed to extract
		zipPut16(directory, 0);
		zipPut16(directory, method);
		zipPut16(directory, 0);
		zipPut16(directory, 0x21);
		zipPut32(directory, crc);
		zipPut32(directory, (uint32_t)data.size());
		zipPut32(directory, (uint32_t)content.size());
		zipPut16(directory, (uint32_t)name.size());
		zipPut16(directory, 0); // extra field
		zipPut16(directory, 0); // comment
		zipPut16(directory, 0); // disk
		zipPut16(directory, 0); // internal attributes
		zipPut32(directory, 0); // external attributes
		zipPut32(directory, offset);
		directory += name;
	}
	uint32_t directoryOffset = (uint32_t)archive.size();
	archive += directory;
	// the end of the central directory
	zipPut32(archive, 0x06054b50);
	zipPut16(archive, 0);
	zipPut16(archive, 0);
	zipPut16(archive, (uint32_t)files.size());
	zipPut16(archive, (uint32_t)files.size());
	zipPut32(archive, (uint32_t)directory.size());
	zipPut32(archive, directoryOffset);
	zipPut16(archive, 0);
	return archive;
}

//--------------------------------------------------------------
// writes bytes to a file, and returns an error, or an empty string
static std::string writeFile(const std::string& path, const std::string& bytes)
{
	std::ofstream file(path, std::ios::binary);
	if (!file.is_open()) return "could not write " + path;
	file.write(bytes.data(), (std::streamsize)bytes.size());
	if (!file) return "could not write " + path;
	return "";
}

//--------------------------------------------------------------
ScoreExporter::ScoreExporter(SharedData& sharedData, const std::vector<int>& instrumentOrder) : data(sharedData), order(instrumentOrder)
{
}

//--------------------------------------------------------------
static std::string xmlEscape(const std::string& str)
{
	std::string out;
	for (char c : str) {
		if (c == '&') out += "&amp;";
		else if (c == '<') out += "&lt;";
		else if (c == '>') out += "&gt;";
		else if (c == '"') out += "&quot;";
		else out += c;
	}
	return out;
}

static long gcdOf(long a, long b) { while (b) { long t = a % b; a = b; b = t; } return a < 0 ? -a : a; }
static long lcmOf(long a, long b) { return a / gcdOf(a, b) * b; }

// a number written without trailing zeros (e.g. 120, 0.5, 97.5)
static std::string numberStr(double value)
{
	char buf[32];
	snprintf(buf, sizeof(buf), "%.2f", value);
	std::string s = buf;
	while (s.back() == '0') s.pop_back();
	if (s.back() == '.') s.pop_back();
	return s;
}

//--------------------------------------------------------------
std::string ScoreExporter::musicXML(const std::vector<ExportBar>& bars, const std::string& title)
{
	// durations are in divisions of a quarter note: the 64 ticks of a quarter (see MINDUR), times what the tuplets need
	// so that every note inside a tuplet has a whole number of them (the scale of a note in nested tuplets is their product)
	auto tupletScale = [&](Instrument& inst, int bar, int i, long& actual, long& normal) {
		actual = normal = 1;
		for (const auto& t : inst.scoreTupletStartStop[bar]) {
			if (i >= (int)t.second.first && i <= (int)t.second.second) {
				actual *= inst.scoreTupletRatios[bar][t.first].first;
				normal *= inst.scoreTupletRatios[bar][t.first].second;
			}
		}
	};
	long multiplier = 1;
	for (const ExportBar& exportBar : bars) {
		int bar = exportBar.bar;
		for (int ndx : order) {
			Instrument& inst = data.instruments[ndx];
			for (int i = 0; i < (int)inst.scoreNotes[bar].size(); i++) {
				long actual, normal;
				tupletScale(inst, bar, i, actual, normal);
				multiplier = lcmOf(multiplier, actual / gcdOf(actual, normal));
			}
		}
	}
	long divisions = 64 * multiplier;
	static const char* steps = "CDEFGAB";
	static const int naturalSemitones[7] = {0, 2, 4, 5, 7, 9, 11};
	static const char* accidentalNames[9] = {"flat-flat", "three-quarters-flat", "flat", "quarter-flat", "natural",
		"quarter-sharp", "sharp", "three-quarters-sharp", "double-sharp"};
	static const char* dynamicNames[8] = {"ppp", "pp", "p", "mp", "mf", "f", "ff", "fff"};
	auto typeOf = [](int value) -> std::string {
		switch (value) {
			case 1: return "whole";
			case 2: return "half";
			case 4: return "quarter";
			case 8: return "eighth";
			case 16: return "16th";
			case 32: return "32nd";
			case 64: return "64th";
			case 128: return "128th";
			default: return "256th";
		}
	};
	std::string xml = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"no\"?>\n"
		"<!DOCTYPE score-partwise PUBLIC \"-//Recordare//DTD MusicXML 4.0 Partwise//EN\" \"http://www.musicxml.org/dtds/partwise.dtd\">\n"
		"<score-partwise version=\"4.0\">\n"
		"  <work>\n    <work-title>" + xmlEscape(title) + "</work-title>\n  </work>\n"
		"  <identification>\n" + (data.composer.empty() ? std::string() : "    <creator type=\"composer\">" + xmlEscape(data.composer) + "</creator>\n") +
		"    <encoding>\n      <software>LiveLily</software>\n    </encoding>\n  </identification>\n"
		"  <part-list>\n";
	for (size_t p = 0; p < order.size(); p++) {
		xml += "    <score-part id=\"P" + std::to_string(p + 1) + "\">\n      <part-name>" + xmlEscape(data.instruments[order[p]].getName()) +
			"</part-name>\n    </score-part>\n";
	}
	xml += "  </part-list>\n";
	for (size_t p = 0; p < order.size(); p++) {
		Instrument& inst = data.instruments[order[p]];
		bool rhythm = inst.isRhythm();
		int transposition = inst.getTransposition();
		xml += "  <part id=\"P" + std::to_string(p + 1) + "\">\n";
		int prevNumerator = -1, prevDenominator = -1, prevClef = -1, prevOttava = 0;
		double prevTempo = -1;
		std::string prevTempoMark;
		bool slurOpen = false, tieToNext = false, wedgeOpen = false, glissToNext = false;
		for (size_t m = 0; m < bars.size(); m++) {
			int bar = bars[m].bar;
			bool silent = (std::find(bars[m].silent.begin(), bars[m].silent.end(), order[p]) != bars[m].silent.end());
			xml += "    <measure number=\"" + std::to_string(m + 1) + "\">\n";
			int numerator = data.numerator[bar], denominator = data.denominator[bar];
			int clef = (rhythm ? 3 : inst.getClef(bar));
			bool newMeter = (numerator != prevNumerator || denominator != prevDenominator);
			if (m == 0 || newMeter || clef != prevClef) {
				xml += "      <attributes>\n";
				if (m == 0) xml += "        <divisions>" + std::to_string(divisions) + "</divisions>\n        <key>\n          <fifths>0</fifths>\n        </key>\n";
				if (newMeter) xml += "        <time>\n          <beats>" + std::to_string(numerator) + "</beats>\n          <beat-type>" + std::to_string(denominator) + "</beat-type>\n        </time>\n";
				if (m == 0 || clef != prevClef) {
					if (clef == 3) xml += "        <clef>\n          <sign>percussion</sign>\n        </clef>\n";
					else if (clef == 1) xml += "        <clef>\n          <sign>F</sign>\n          <line>4</line>\n        </clef>\n";
					else if (clef == 2) xml += "        <clef>\n          <sign>C</sign>\n          <line>3</line>\n        </clef>\n";
					else xml += "        <clef>\n          <sign>G</sign>\n          <line>2</line>\n        </clef>\n";
				}
				xml += "      </attributes>\n";
				prevNumerator = numerator;
				prevDenominator = denominator;
				prevClef = clef;
			}
			// the tempo, in the first part, when it changes, or its mark does (e.g. 4 = 90 and then 4. = 60, which is as fast)
			// the mark in the unit of \tempo, and the speed in quarter notes per minute
			double tempo = data.tempo[bar];
			int base = data.tempoBaseForScore[bar];
			if (base != 1 && base != 2 && base != 4 && base != 8 && base != 16) base = 4;
			bool dot = data.BPMDisplayHasDot[bar];
			std::string tempoMark = std::to_string(base) + (dot ? "." : "");
			if (p == 0 && tempo > 0 && (tempo != prevTempo || tempoMark != prevTempoMark)) {
				prevTempoMark = tempoMark;
				double unitTicks = (256.0 / base) * (dot ? 1.5 : 1.0);
				double perMinute = 60000.0 / (tempo * unitTicks);
				double qpm = 60000.0 / (tempo * 64.0);
				xml += "      <direction placement=\"above\">\n        <direction-type>\n          <metronome>\n            <beat-unit>" + typeOf(base) +
					"</beat-unit>\n" + std::string(dot ? "            <beat-unit-dot/>\n" : "") + "            <per-minute>" + numberStr(perMinute) +
					"</per-minute>\n          </metronome>\n        </direction-type>\n        <sound tempo=\"" + numberStr(qpm) + "\"/>\n      </direction>\n";
				prevTempo = tempo;
			}
			// an instrument that is silent in the bar (muted, or not soloed, in a performance) has a whole bar rest
			// and what was open in it before (a hairpin, a slur, a tie, a glissando) ends there
			if (silent) {
				if (wedgeOpen) xml += "      <direction>\n        <direction-type>\n          <wedge type=\"stop\"/>\n        </direction-type>\n      </direction>\n";
				wedgeOpen = slurOpen = tieToNext = glissToNext = false;
				xml += "      <note>\n        <rest measure=\"yes\"/>\n        <duration>" + std::to_string((long)data.numBeats[bar] * multiplier) +
					"</duration>\n        <voice>1</voice>\n      </note>\n    </measure>\n";
				continue;
			}
			const std::vector<std::vector<int>>& notes = inst.scoreNotes[bar];
			size_t textNdx = 0;
			// a hairpin that is open at the end of the bar goes on into the next one, where the next dynamic or \! ends it
			// (LiveLily ends it at the last note of the bar, see Instrument::openDynamicsRamp)
			bool rampGoesOn = (inst.openDynamicsRamp.count(bar) && inst.openDynamicsRamp[bar].first >= 0);
			// the alterations in effect in the measure, by the step and octave of a note, which an accidental changes until the end
			// of the measure (as the key has none, a note without an accidental is natural)
			std::map<std::pair<int, int>, double> alterationsInEffect;
			for (int i = 0; i < (int)notes.size(); i++) {
				bool rest = (notes[i].empty() || notes[i][0] < 0);
				// what comes before the note: its texts, dynamic, hairpin, and ottava
				if (i < (int)inst.textIndexes[bar].size()) {
					for (int placement : inst.textIndexes[bar][i]) {
						if (placement == 0 || textNdx >= inst.scoreTexts[bar].size()) continue;
						xml += "      <direction placement=\"" + std::string(placement > 0 ? "above" : "below") + "\">\n        <direction-type>\n          <words>" +
							xmlEscape(inst.scoreTexts[bar][textNdx++]) + "</words>\n        </direction-type>\n      </direction>\n";
					}
				}
				bool rampEnds = (i < (int)inst.scoreDynamicsRampEnd[bar].size() && inst.scoreDynamicsRampEnd[bar][i] == i &&
						!(rampGoesOn && i == (int)notes.size() - 1));
				bool dynamicHere = (i < (int)inst.scoreDynamics[bar].size() && inst.scoreDynamics[bar][i] >= 0);
				if (wedgeOpen && (rampEnds || dynamicHere)) {
					xml += "      <direction>\n        <direction-type>\n          <wedge type=\"stop\"/>\n        </direction-type>\n      </direction>\n";
					wedgeOpen = false;
				}
				if (i < (int)inst.scoreDynamics[bar].size() && inst.scoreDynamics[bar][i] >= 0 && inst.scoreDynamics[bar][i] < 8) {
					xml += "      <direction placement=\"below\">\n        <direction-type>\n          <dynamics>\n            <" +
						std::string(dynamicNames[inst.scoreDynamics[bar][i]]) + "/>\n          </dynamics>\n        </direction-type>\n      </direction>\n";
				}
				if (i < (int)inst.scoreDynamicsRampStart[bar].size() && inst.scoreDynamicsRampStart[bar][i] == i) {
					bool crescendo = (i < (int)inst.scoreDynamicsRampDir[bar].size() && inst.scoreDynamicsRampDir[bar][i] == 1);
					xml += "      <direction placement=\"below\">\n        <direction-type>\n          <wedge type=\"" + std::string(crescendo ? "crescendo" : "diminuendo") +
						"\"/>\n        </direction-type>\n      </direction>\n";
					wedgeOpen = true;
				}
				int ottava = (i < (int)inst.scoreOttavas[bar].size() ? inst.scoreOttavas[bar][i] : 0);
				if (ottava != prevOttava) {
					int prevSize = (std::abs(prevOttava) == 2 ? 15 : 8), size = (std::abs(ottava) == 2 ? 15 : 8);
					if (prevOttava != 0) xml += "      <direction>\n        <direction-type>\n          <octave-shift type=\"stop\" size=\"" + std::to_string(prevSize) + "\"/>\n        </direction-type>\n      </direction>\n";
					// 8va is written an octave lower than it sounds, which MusicXML calls a shift down
					if (ottava != 0) xml += "      <direction>\n        <direction-type>\n          <octave-shift type=\"" + std::string(ottava > 0 ? "down" : "up") +
						"\" size=\"" + std::to_string(size) + "\"/>\n        </direction-type>\n      </direction>\n";
					prevOttava = ottava;
				}
				// the duration, with the dots and the tuplets
				int dots = (i < (int)inst.scoreDotIndexes[bar].size() && inst.scoreDotIndexes[bar][i] ? (int)inst.scoreDotsCounter[bar][i] : 0);
				long written = inst.scoreDurs[bar][i];
				long undotted = written * (1L << dots) / ((1L << (dots + 1)) - 1);
				long actual, normal;
				tupletScale(inst, bar, i, actual, normal);
				long duration = written * multiplier * normal / actual;
				// a whole-bar rest (r1) in any meter
				bool measureRest = (rest && notes.size() == 1 && written == MINDUR && data.numBeats[bar] != MINDUR);
				if (measureRest) duration = (long)data.numBeats[bar] * multiplier;
				int value = (undotted > 0 ? (int)(MINDUR / undotted) : 4);
				bool tieStop = tieToNext, glissStop = glissToNext;
				tieToNext = (!rest && i < (int)inst.tieIndexes[bar].size() && inst.tieIndexes[bar][i] == i);
				glissToNext = (!rest && i < (int)inst.scoreGlissandi[bar].size() && inst.scoreGlissandi[bar][i] == 1);
				if (rest) tieStop = glissStop = false;
				// the slurs that stop and start at the note (a note can stop one and start another)
				bool slurStop = false, slurStart = false;
				for (const std::pair<int, int>& slur : inst.slurIndexes[bar]) {
					if (slur.second == i && slurOpen) slurStop = true;
					if (slur.first == i) slurStart = true;
				}
				if (slurStop) slurOpen = false;
				if (slurStart) slurOpen = true;
				bool tupletStart = false, tupletStop = false;
				for (const auto& t : inst.scoreTupletStartStop[bar]) {
					if ((int)t.second.first == i) tupletStart = true;
					if ((int)t.second.second == i) tupletStop = true;
				}
				std::vector<std::string> articulationNames;
				bool trill = false;
				if (!rest && i < (int)inst.articulations[bar].size()) {
					for (int a : inst.articulations[bar][i]) {
						if (a == 1) articulationNames.push_back("strong-accent");
						else if (a == 2) trill = true;
						else if (a == 3) articulationNames.push_back("tenuto");
						else if (a == 4) articulationNames.push_back("staccatissimo");
						else if (a == 5) articulationNames.push_back("accent");
						else if (a == 6) articulationNames.push_back("staccato");
						else if (a == 7) articulationNames.push_back("detached-legato");
					}
				}
				int members = (rest ? 1 : (int)notes[i].size());
				for (int j = 0; j < members; j++) {
					std::string accidental;
					xml += "      <note>\n";
					if (j > 0) xml += "        <chord/>\n";
					if (rest) {
						xml += (measureRest ? "        <rest measure=\"yes\"/>\n" : "        <rest/>\n");
					}
					else if (rhythm) {
						xml += "        <unpitched>\n          <display-step>B</display-step>\n          <display-octave>4</display-octave>\n        </unpitched>\n";
					}
					else {
						int letter = std::max(0, std::min(6, notes[i][j]));
						int octave = (j < (int)inst.scoreOctaves[bar][i].size() ? inst.scoreOctaves[bar][i][j] : 1);
						// the alteration from the written pitch: the note as it sounds (a cluster has all its notes there, of which the
						// first and the last are written), with the transposition and the ottava of the score
						const std::vector<float>& sounding = inst.notes[bar][i];
						float pitch = (sounding.size() == notes[i].size() ? sounding[j] : (j == 0 ? sounding.front() : sounding.back()));
						double writtenPitch = pitch + transposition - 12.0 * ottava;
						double alter = writtenPitch - (48 + 12 * octave + naturalSemitones[letter]);
						// its accidental, if its alteration is not the one in effect, apart from a note tied to the one before it
						long quarterTones = std::lround(alter * 2);
						alter = quarterTones / 2.0;
						std::pair<int, int> place = std::make_pair(letter, octave);
						auto inEffect = alterationsInEffect.find(place);
						double before = (inEffect == alterationsInEffect.end() ? 0.0 : inEffect->second);
						if (!tieStop && alter != before && quarterTones >= -4 && quarterTones <= 4) accidental = accidentalNames[quarterTones + 4];
						alterationsInEffect[place] = alter;
						xml += "        <pitch>\n          <step>" + std::string(1, steps[letter]) + "</step>\n";
						if (std::fabs(alter) > 0.01) xml += "          <alter>" + numberStr(alter) + "</alter>\n";
						xml += "          <octave>" + std::to_string(octave + 3) + "</octave>\n        </pitch>\n";
					}
					xml += "        <duration>" + std::to_string(duration) + "</duration>\n";
					if (tieStop) xml += "        <tie type=\"stop\"/>\n";
					if (tieToNext) xml += "        <tie type=\"start\"/>\n";
					xml += "        <voice>1</voice>\n";
					if (!measureRest) {
						xml += "        <type>" + typeOf(value) + "</type>\n";
						for (int d = 0; d < dots; d++) xml += "        <dot/>\n";
					}
					if (!accidental.empty()) xml += "        <accidental>" + accidental + "</accidental>\n";
					if (actual != 1 || normal != 1) {
						xml += "        <time-modification>\n          <actual-notes>" + std::to_string(actual) + "</actual-notes>\n          <normal-notes>" +
							std::to_string(normal) + "</normal-notes>\n        </time-modification>\n";
					}
					if (!rest && i < (int)inst.scoreHarmonics[bar].size() && j < (int)inst.scoreHarmonics[bar][i].size() && inst.scoreHarmonics[bar][i][j]) {
						xml += "        <notehead>diamond</notehead>\n";
					}
					// the marks of the note, on the first note of a chord only, apart from the ties, which every note of a chord has
					std::string notations;
					if (tieStop) notations += "          <tied type=\"stop\"/>\n";
					if (tieToNext) notations += "          <tied type=\"start\"/>\n";
					if (j == 0) {
						if (slurStop) notations += "          <slur type=\"stop\" number=\"1\"/>\n";
						if (slurStart) notations += "          <slur type=\"start\" number=\"1\"/>\n";
						if (tupletStart) notations += "          <tuplet type=\"start\" bracket=\"yes\"/>\n";
						if (tupletStop) notations += "          <tuplet type=\"stop\"/>\n";
						if (glissStop) notations += "          <glissando type=\"stop\" line-type=\"solid\"/>\n";
						if (glissToNext) notations += "          <glissando type=\"start\" line-type=\"solid\"/>\n";
						if (!articulationNames.empty()) {
							notations += "          <articulations>\n";
							for (const std::string& name : articulationNames) notations += "            <" + name + "/>\n";
							notations += "          </articulations>\n";
						}
						if (trill) notations += "          <ornaments>\n            <trill-mark/>\n          </ornaments>\n";
					}
					if (!notations.empty()) xml += "        <notations>\n" + notations + "        </notations>\n";
					xml += "      </note>\n";
				}
			}
			// a hairpin still open at the end of the last bar ends there
			if (wedgeOpen && m + 1 == bars.size()) {
				xml += "      <direction>\n        <direction-type>\n          <wedge type=\"stop\"/>\n        </direction-type>\n      </direction>\n";
				wedgeOpen = false;
			}
			xml += "    </measure>\n";
		}
		xml += "  </part>\n";
	}
	xml += "</score-partwise>\n";
	return xml;
}

//--------------------------------------------------------------
std::string ScoreExporter::writeMusicXML(const std::vector<ExportBar>& bars, const std::string& title, const std::string& path, bool compressed)
{
	std::string xml = musicXML(bars, title);
	if (!compressed) return writeFile(path, xml);
	// a compressed MusicXML file is a zip archive with the mimetype first, the container that names the score, and the score
	std::string container = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<container>\n  <rootfiles>\n"
		"    <rootfile full-path=\"score.musicxml\" media-type=\"application/vnd.recordare.musicxml+xml\"/>\n  </rootfiles>\n</container>\n";
	std::string error;
	std::string archive = zipArchive({{"mimetype", "application/vnd.recordare.musicxml"}, {"META-INF/container.xml", container},
		{"score.musicxml", xml}}, error);
	if (!error.empty()) return error;
	return writeFile(path, archive);
}

//--------------------------------------------------------------
// the numbers of a MIDI file are big-endian, and its times variable-length
static void midiPut(std::string& out, uint32_t value, int numBytes)
{
	for (int i = numBytes - 1; i >= 0; i--) out += (char)((value >> (8 * i)) & 0xff);
}

static void midiPutVarLen(std::string& out, uint32_t value)
{
	char bytes[5];
	int n = 0;
	bytes[n++] = (char)(value & 0x7f);
	while (value >>= 7) bytes[n++] = (char)((value & 0x7f) | 0x80);
	while (n > 0) out += bytes[--n];
}

namespace {
	// an event of a track: its time in ticks, an order among the events at the same time, and its bytes
	struct MidiEvent {
		long tick;
		int priority;
		std::string bytes;
	};
}

// a track of events, sorted by time (and order), with the end of the track
static std::string midiTrack(std::vector<MidiEvent> events)
{
	std::stable_sort(events.begin(), events.end(), [](const MidiEvent& a, const MidiEvent& b) {
		return a.tick != b.tick ? a.tick < b.tick : a.priority < b.priority;
	});
	std::string body;
	long last = 0;
	for (const MidiEvent& e : events) {
		midiPutVarLen(body, (uint32_t)(e.tick - last));
		body += e.bytes;
		last = e.tick;
	}
	body += std::string("\x00\xff\x2f\x00", 4);
	std::string track = "MTrk";
	midiPut(track, (uint32_t)body.size(), 4);
	return track + body;
}

static std::string metaEvent(int type, const std::string& data)
{
	std::string bytes = "\xff";
	bytes += (char)type;
	midiPutVarLen(bytes, (uint32_t)data.size());
	return bytes + data;
}

//--------------------------------------------------------------
std::string ScoreExporter::midiFile(const std::vector<ExportBar>& bars)
{
	// 960 ticks per quarter note, which is 64 ticks of LiveLily (see MINDUR), so 15 for each of them
	const long ticksPerQuarter = 960, scale = 15;
	std::vector<long> barStarts;
	long total = 0;
	for (const ExportBar& exportBar : bars) {
		int bar = exportBar.bar;
		barStarts.push_back(total);
		total += (long)data.numBeats[bar] * scale;
	}
	std::vector<std::string> tracks;
	// the first track has the meters and tempi of the bars
	std::vector<MidiEvent> tempoTrack;
	int prevNumerator = -1, prevDenominator = -1;
	double prevTempo = -1;
	for (size_t m = 0; m < bars.size(); m++) {
		int bar = bars[m].bar;
		int numerator = data.numerator[bar], denominator = data.denominator[bar];
		if (numerator != prevNumerator || denominator != prevDenominator) {
			int power = 0;
			while ((1 << power) < denominator) power++;
			std::string ts;
			ts += (char)numerator;
			ts += (char)power;
			ts += (char)24;
			ts += (char)8;
			tempoTrack.push_back({barStarts[m], 0, metaEvent(0x58, ts)});
			prevNumerator = numerator;
			prevDenominator = denominator;
		}
		double tempo = data.tempo[bar];
		if (tempo > 0 && tempo != prevTempo) {
			// microseconds per quarter note, from the milliseconds of one of the 64 ticks of a quarter
			uint32_t usPerQuarter = (uint32_t)std::lround(tempo * 64.0 * 1000.0);
			std::string t;
			midiPut(t, usPerQuarter, 3);
			tempoTrack.push_back({barStarts[m], 1, metaEvent(0x51, t)});
			prevTempo = tempo;
		}
	}
	tracks.push_back(midiTrack(tempoTrack));
	// then a track for every instrument, each on a channel of its own (skipping the channel of percussion, 10)
	// and the rhythmic instruments on channel 10
	int nextChannel = 0;
	for (int ndx : order) {
		Instrument& inst = data.instruments[ndx];
		int channel;
		if (inst.isRhythm()) channel = 9;
		else {
			if (nextChannel == 9) nextChannel++;
			channel = nextChannel % 16;
			nextChannel++;
		}
		std::vector<MidiEvent> events;
		events.push_back({0, -2, metaEvent(0x03, inst.getName())});
		// the pitch bend range of 12 semitones, as LiveLily bends for quarter tones (see Instrument::pitchBendVals)
		if (!inst.isRhythm()) {
			const int rpn[4][2] = {{101, 0}, {100, 0}, {6, 12}, {38, 0}};
			for (const auto& cc : rpn) {
				std::string b;
				b += (char)(0xb0 | channel);
				b += (char)cc[0];
				b += (char)cc[1];
				events.push_back({0, -1, b});
			}
		}
		// the notes of all the bars in a row, as the sequencer plays them
		struct Played {
			long onset, length;
			std::vector<int> pitches;
			int velocity, bend, articulation;
			bool rest, tied, slurred;
		};
		std::vector<Played> played;
		for (size_t m = 0; m < bars.size(); m++) {
			int bar = bars[m].bar;
			long onset = barStarts[m];
			// an instrument that is silent in the bar (muted, or not soloed) plays nothing in it, as a rest of the whole bar
			if (std::find(bars[m].silent.begin(), bars[m].silent.end(), ndx) != bars[m].silent.end()) {
				Played n = {onset, (long)data.numBeats[bar] * scale, {}, 72, 0, 0, true, false, false};
				played.push_back(n);
				continue;
			}
			for (int i = 0; i < (int)inst.durs[bar].size(); i++) {
				Played n;
				n.onset = onset;
				n.length = (long)inst.durs[bar][i] * scale;
				onset += n.length;
				n.rest = (i >= (int)inst.midiNotes[bar].size() || inst.midiNotes[bar][i].empty() || inst.midiNotes[bar][i][0] < 0);
				if (!n.rest) {
					for (int pitch : inst.midiNotes[bar][i]) {
						int sent = (inst.isRhythm() && inst.rhythmNote >= 0 ? inst.rhythmNote : pitch);
						if (std::find(n.pitches.begin(), n.pitches.end(), sent) == n.pitches.end()) n.pitches.push_back(std::max(0, std::min(127, sent)));
					}
				}
				n.velocity = (i < (int)inst.midiVels[bar].size() ? std::max(1, std::min(127, inst.midiVels[bar][i])) : 72);
				n.bend = (i < (int)inst.pitchBendVals[bar].size() ? inst.pitchBendVals[bar][i] : 0);
				n.articulation = (i < (int)inst.articulations[bar].size() && !inst.articulations[bar][i].empty() ? inst.articulations[bar][i][0] : 0);
				if (n.articulation < 0 || n.articulation > 7) n.articulation = 0;
				n.tied = (i < (int)inst.tieIndexes[bar].size() && inst.tieIndexes[bar][i] == i);
				n.slurred = (i < (int)inst.isSlurred[bar].size() && inst.isSlurred[bar][i]);
				played.push_back(n);
			}
		}
		// a note sounds for its share of its duration (see \notedur), a tied note goes on into the next one if it has the same pitches,
		// and a slurred note lasts until the next one starts, with the pitches they share held (see Sequencer)
		std::vector<int> carried;
		int lastBend = 0;
		for (size_t k = 0; k < played.size(); k++) {
			const Played& n = played[k];
			if (n.rest) {
				carried.clear();
				continue;
			}
			if (n.bend != lastBend && !inst.isRhythm()) {
				std::string b;
				b += (char)(0xe0 | channel);
				int value = std::max(0, std::min(16383, n.bend + 8192));
				b += (char)(value & 0x7f);
				b += (char)((value >> 7) & 0x7f);
				events.push_back({n.onset, 1, b});
				lastBend = n.bend;
			}
			for (int pitch : n.pitches) {
				if (std::find(carried.begin(), carried.end(), pitch) != carried.end()) continue;
				std::string b;
				b += (char)(0x90 | channel);
				b += (char)pitch;
				b += (char)n.velocity;
				events.push_back({n.onset, 2, b});
			}
			const Played* next = (k + 1 < played.size() && !played[k + 1].rest ? &played[k + 1] : nullptr);
			std::vector<int> sortedThis = n.pitches, sortedNext;
			std::sort(sortedThis.begin(), sortedThis.end());
			if (next) {
				sortedNext = next->pitches;
				std::sort(sortedNext.begin(), sortedNext.end());
			}
			std::vector<int> nextCarried;
			auto noteOff = [&](int pitch, long tick, int priority) {
				std::string b;
				b += (char)(0x80 | channel);
				b += (char)pitch;
				b += (char)64;
				events.push_back({tick, priority, b});
			};
			if (next && n.tied && sortedThis == sortedNext) {
				nextCarried = n.pitches;
			}
			else if (next && n.slurred) {
				// legato: the next note starts before this one stops, apart from the pitches they share, which go on
				for (int pitch : n.pitches) {
					if (std::find(next->pitches.begin(), next->pitches.end(), pitch) != next->pitches.end()) nextCarried.push_back(pitch);
					else noteOff(pitch, next->onset, 3);
				}
			}
			else {
				long length = (long)std::lround((double)n.length * inst.durPercentages[n.articulation]);
				for (int pitch : n.pitches) noteOff(pitch, n.onset + std::max(1L, length), 0);
			}
			carried = nextCarried;
		}
		tracks.push_back(midiTrack(events));
	}
	std::string file = "MThd";
	midiPut(file, 6, 4);
	midiPut(file, 1, 2);
	midiPut(file, (uint32_t)tracks.size(), 2);
	midiPut(file, (uint32_t)ticksPerQuarter, 2);
	for (const std::string& track : tracks) file += track;
	return file;
}

//--------------------------------------------------------------
std::string ScoreExporter::writeMIDI(const std::vector<ExportBar>& bars, const std::string& path)
{
	return writeFile(path, midiFile(bars));
}
