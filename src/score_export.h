#ifndef SCORE_EXPORT_H
#define SCORE_EXPORT_H

#include <string>
#include <vector>

struct SharedData;

// a bar to write, by its index, with the instruments that are silent in it (muted, or not soloed, in a performance)
struct ExportBar {
	int bar;
	std::vector<int> silent;
};

// writes bars of LiveLily, the bars of a loop in their order, or what the sequencer has played, as MusicXML (.musicxml
// uncompressed, or .mxl, compressed) or as a Standard MIDI File (.mid), see \barname.export, \loopname.export, and \score.export
// the MusicXML is the score as LiveLily writes it (notes, rests, chords, accidentals, dots, tuplets, ties, slurs,
// dynamics and hairpins, articulations, meters, tempi, clefs), and the MIDI file what the bars play
// (one track per instrument, at the tempi of the bars)
class ScoreExporter
{
	public:
		ScoreExporter(SharedData& data, const std::vector<int>& instrumentOrder);
		// the bars to write, by their indexes, in the order they play, and the title of the score (the name of the bar or loop)
		// returns an error, or an empty string
		std::string writeMusicXML(const std::vector<ExportBar>& bars, const std::string& title, const std::string& path, bool compressed);
		std::string writeMIDI(const std::vector<ExportBar>& bars, const std::string& path);
		// the MusicXML text of the bars (what writeMusicXML() writes, or puts in the archive of a .mxl)
		std::string musicXML(const std::vector<ExportBar>& bars, const std::string& title);
		// the bytes of the MIDI file of the bars
		std::string midiFile(const std::vector<ExportBar>& bars);
	private:
		SharedData& data;
		std::vector<int> order;
};

// a zip archive with its files, by name, as a compressed MusicXML file (.mxl) is: the first file stored as it is, and the others
// compressed (deflate), or an empty string and an error
std::string zipArchive(const std::vector<std::pair<std::string, std::string>>& files, std::string& error);

#endif
