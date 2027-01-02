#include <map>
#include <string>

// Python classes for the signal generators of Pyo (https://belangeo.github.io/pyo/api/classes/generators.html)
// made with the @pyoObj decorator (see pyoobj.py), by the lowercase name of the Pyo class
// every class plays its generator through an Adsr envelope, and has the same interface:
// setFreq() sets the frequency (the carrier of FM and CrossFM, and nothing for noise, audio input, sound files, and the chaotic attractors)
// setAmp() starts the envelope at an amplitude, and releases it with an amplitude of 0
// the decorator also makes a setter for every other parameter of build() (e.g. setRatio() for FM)
// the classes are named after the Pyo classes with "Synth" at the end, as a class with the same name (e.g. Sine)
// would replace the Pyo class it uses, and creating it would then call itself
std::map<std::string, std::string> pyoClasses = {
	{"blit", R"PY(@pyoObj
class BlitSynth:
	def build(self, freq=440, amp=0.5, harms=40):
		self.adsr = Adsr(mul=amp)
		self.blit = Blit(freq=freq, harms=harms)
		self.out = _livelily_output_(self.blit, self.adsr)
		return self.out
	def setFreq(self, freq):
		self.blit.setFreq(freq)
	def setAmp(self, amp):
		if amp > 0:
			self.adsr.mul = amp
			self.adsr.play()
		else:
			self.adsr.stop())PY"},
	{"brownnoise", R"PY(@pyoObj
class BrownNoiseSynth:
	def build(self, amp=0.5):
		self.adsr = Adsr(mul=amp)
		self.brownnoise = BrownNoise()
		self.out = _livelily_output_(self.brownnoise, self.adsr)
		return self.out
	def setFreq(self, freq):
		# noise has no frequency, this method is here so that all the classes can be used in the same way
		pass
	def setAmp(self, amp):
		if amp > 0:
			self.adsr.mul = amp
			self.adsr.play()
		else:
			self.adsr.stop())PY"},
	{"chenlee", R"PY(@pyoObj
class ChenLeeSynth:
	def build(self, pitch=0.25, amp=0.5, chaos=0.5, stereo=False):
		self.adsr = Adsr(mul=amp)
		self.chenlee = ChenLee(pitch=pitch, chaos=chaos, stereo=stereo)
		self.out = _livelily_output_(self.chenlee, self.adsr)
		return self.out
	def setFreq(self, freq):
		# chaotic attractors have no frequency, and their pitch (0 to 1) is the speed of their variations, which a frequency
		# would set to its highest, and which would replace the pitch set by hand (e.g. \instname.chenlee pitch 0.2) at every note
		# so the notes give only the rhythm and the dynamics, and arithmetic of the note sets the pitch from them (e.g. pitch {\div note 4186})
		pass
	def setAmp(self, amp):
		if amp > 0:
			self.adsr.mul = amp
			self.adsr.play()
		else:
			self.adsr.stop())PY"},
	{"crossfm", R"PY(@pyoObj
class CrossFMSynth:
	def build(self, freq=440, amp=0.5, ratio=0.5, ind1=2, ind2=2):
		self.adsr = Adsr(mul=amp)
		self.crossfm = CrossFM(carrier=freq, ratio=ratio, ind1=ind1, ind2=ind2)
		self.out = _livelily_output_(self.crossfm, self.adsr)
		return self.out
	def setFreq(self, freq):
		self.crossfm.setCarrier(freq)
	def setAmp(self, amp):
		if amp > 0:
			self.adsr.mul = amp
			self.adsr.play()
		else:
			self.adsr.stop())PY"},
	{"fastsine", R"PY(@pyoObj
class FastSineSynth:
	def build(self, freq=440, amp=0.5):
		self.adsr = Adsr(mul=amp)
		self.fastsine = FastSine(freq=freq)
		self.out = _livelily_output_(self.fastsine, self.adsr)
		return self.out
	def setFreq(self, freq):
		self.fastsine.setFreq(freq)
	def setAmp(self, amp):
		if amp > 0:
			self.adsr.mul = amp
			self.adsr.play()
		else:
			self.adsr.stop()
	def setQuality(self, x):
		self.fastsine.setQuality(x))PY"},
	{"fm", R"PY(@pyoObj
class FMSynth:
	def build(self, freq=440, amp=0.5, ratio=0.5, index=5):
		self.adsr = Adsr(mul=amp)
		self.fm = FM(carrier=freq, ratio=ratio, index=index)
		self.out = _livelily_output_(self.fm, self.adsr)
		return self.out
	def setFreq(self, freq):
		self.fm.setCarrier(freq)
	def setAmp(self, amp):
		if amp > 0:
			self.adsr.mul = amp
			self.adsr.play()
		else:
			self.adsr.stop())PY"},
	{"input", R"PY(@pyoObj
class InputSynth:
	def build(self, amp=0.5):
		self.adsr = Adsr(mul=amp)
		self.input = Input(chnl=0)
		self.out = _livelily_output_(self.input, self.adsr)
		return self.out
	def setFreq(self, freq):
		# an audio input has no frequency, this method is here so that all the classes can be used in the same way
		pass
	def setAmp(self, amp):
		if amp > 0:
			self.adsr.mul = amp
			self.adsr.play()
		else:
			self.adsr.stop())PY"},
	{"lfo", R"PY(@pyoObj
class LFOSynth:
	def build(self, freq=440, amp=0.5, sharp=0.5):
		self.adsr = Adsr(mul=amp)
		self.lfo = LFO(freq=freq, sharp=sharp, type=0)
		self.out = _livelily_output_(self.lfo, self.adsr)
		return self.out
	def setFreq(self, freq):
		self.lfo.setFreq(freq)
	def setAmp(self, amp):
		if amp > 0:
			self.adsr.mul = amp
			self.adsr.play()
		else:
			self.adsr.stop()
	def setType(self, x):
		self.lfo.setType(x))PY"},
	{"lorenz", R"PY(@pyoObj
class LorenzSynth:
	def build(self, pitch=0.25, amp=0.5, chaos=0.5, stereo=False):
		self.adsr = Adsr(mul=amp)
		self.lorenz = Lorenz(pitch=pitch, chaos=chaos, stereo=stereo)
		self.out = _livelily_output_(self.lorenz, self.adsr)
		return self.out
	def setFreq(self, freq):
		# chaotic attractors have no frequency, and their pitch (0 to 1) is the speed of their variations, which a frequency
		# would set to its highest, and which would replace the pitch set by hand (e.g. \instname.chenlee pitch 0.2) at every note
		# so the notes give only the rhythm and the dynamics, and arithmetic of the note sets the pitch from them (e.g. pitch {\div note 4186})
		pass
	def setAmp(self, amp):
		if amp > 0:
			self.adsr.mul = amp
			self.adsr.play()
		else:
			self.adsr.stop())PY"},
	{"noise", R"PY(@pyoObj
class NoiseSynth:
	def build(self, amp=0.5):
		self.adsr = Adsr(mul=amp)
		self.noise = Noise()
		self.out = _livelily_output_(self.noise, self.adsr)
		return self.out
	def setFreq(self, freq):
		# noise has no frequency, this method is here so that all the classes can be used in the same way
		pass
	def setAmp(self, amp):
		if amp > 0:
			self.adsr.mul = amp
			self.adsr.play()
		else:
			self.adsr.stop()
	def setType(self, x):
		self.noise.setType(x))PY"},
	{"sawtooth", R"PY(@pyoObj
class SawtoothSynth:
	def build(self, freq=440, amp=0.5, phase=0):
		self.adsr = Adsr(mul=amp)
		self.wave = Phasor(freq=freq, phase=phase)
		self.out = _livelily_output_(self.wave, self.adsr, self.wave * 2 - 1)
		return self.out
	def setFreq(self, freq):
		self.wave.freq = freq
	def setAmp(self, amp):
		if amp > 0:
			self.adsr.mul = amp
			self.adsr.play()
		else:
			self.adsr.stop())PY"},
	{"square", R"PY(@pyoObj
class SquareSynth:
	def build(self, freq=440, amp=0.5, phase=0):
		self.adsr = Adsr(mul=amp)
		self.wave = Phasor(freq=freq, phase=phase)
		self.out = _livelily_output_(self.wave, self.adsr, Compare(self.wave, comp=0.5, mode="<", mul=2, add=-1))
		return self.out
	def setFreq(self, freq):
		self.wave.freq = freq
	def setAmp(self, amp):
		if amp > 0:
			self.adsr.mul = amp
			self.adsr.play()
		else:
			self.adsr.stop())PY"},
	{"phasor", R"PY(@pyoObj
class PhasorSynth:
	def build(self, freq=440, amp=0.5, phase=0):
		self.adsr = Adsr(mul=amp)
		self.phasor = Phasor(freq=freq, phase=phase)
		self.out = _livelily_output_(self.phasor, self.adsr)
		return self.out
	def setFreq(self, freq):
		self.phasor.setFreq(freq)
	def setAmp(self, amp):
		if amp > 0:
			self.adsr.mul = amp
			self.adsr.play()
		else:
			self.adsr.stop())PY"},
	{"pinknoise", R"PY(@pyoObj
class PinkNoiseSynth:
	def build(self, amp=0.5):
		self.adsr = Adsr(mul=amp)
		self.pinknoise = PinkNoise()
		self.out = _livelily_output_(self.pinknoise, self.adsr)
		return self.out
	def setFreq(self, freq):
		# noise has no frequency, this method is here so that all the classes can be used in the same way
		pass
	def setAmp(self, amp):
		if amp > 0:
			self.adsr.mul = amp
			self.adsr.play()
		else:
			self.adsr.stop())PY"},
	{"rcosc", R"PY(@pyoObj
class RCOscSynth:
	def build(self, freq=440, amp=0.5, sharp=0.25):
		self.adsr = Adsr(mul=amp)
		self.rcosc = RCOsc(freq=freq, sharp=sharp)
		self.out = _livelily_output_(self.rcosc, self.adsr)
		return self.out
	def setFreq(self, freq):
		self.rcosc.setFreq(freq)
	def setAmp(self, amp):
		if amp > 0:
			self.adsr.mul = amp
			self.adsr.play()
		else:
			self.adsr.stop())PY"},
	{"rossler", R"PY(@pyoObj
class RosslerSynth:
	def build(self, pitch=0.25, amp=0.5, chaos=0.5, stereo=False):
		self.adsr = Adsr(mul=amp)
		self.rossler = Rossler(pitch=pitch, chaos=chaos, stereo=stereo)
		self.out = _livelily_output_(self.rossler, self.adsr)
		return self.out
	def setFreq(self, freq):
		# chaotic attractors have no frequency, and their pitch (0 to 1) is the speed of their variations, which a frequency
		# would set to its highest, and which would replace the pitch set by hand (e.g. \instname.chenlee pitch 0.2) at every note
		# so the notes give only the rhythm and the dynamics, and arithmetic of the note sets the pitch from them (e.g. pitch {\div note 4186})
		pass
	def setAmp(self, amp):
		if amp > 0:
			self.adsr.mul = amp
			self.adsr.play()
		else:
			self.adsr.stop())PY"},
	{"sine", R"PY(@pyoObj
class SineSynth:
	def build(self, freq=440, amp=0.5, phase=0):
		self.adsr = Adsr(mul=amp)
		self.sine = Sine(freq=freq, phase=phase)
		self.out = _livelily_output_(self.sine, self.adsr)
		return self.out
	def setFreq(self, freq):
		self.sine.setFreq(freq)
	def setAmp(self, amp):
		if amp > 0:
			self.adsr.mul = amp
			self.adsr.play()
		else:
			self.adsr.stop())PY"},
	{"sineloop", R"PY(@pyoObj
class SineLoopSynth:
	def build(self, freq=440, amp=0.5, feedback=0):
		self.adsr = Adsr(mul=amp)
		self.sineloop = SineLoop(freq=freq, feedback=feedback)
		self.out = _livelily_output_(self.sineloop, self.adsr)
		return self.out
	def setFreq(self, freq):
		self.sineloop.setFreq(freq)
	def setAmp(self, amp):
		if amp > 0:
			self.adsr.mul = amp
			self.adsr.play()
		else:
			self.adsr.stop())PY"},
	{"triangle", R"PY(@pyoObj
class TriangleSynth:
	def build(self, freq=440, amp=0.5, phase=0):
		self.adsr = Adsr(mul=amp)
		self.wave = Phasor(freq=freq, phase=phase)
		self.out = _livelily_output_(self.wave, self.adsr, 1 - Abs(Wrap(self.wave + 0.25) - 0.5) * 4)
		return self.out
	def setFreq(self, freq):
		self.wave.freq = freq
	def setAmp(self, amp):
		if amp > 0:
			self.adsr.mul = amp
			self.adsr.play()
		else:
			self.adsr.stop())PY"},
	{"sumosc", R"PY(@pyoObj
class SumOscSynth:
	def build(self, freq=440, amp=0.5, ratio=0.5, index=0.5):
		self.adsr = Adsr(mul=amp)
		self.sumosc = SumOsc(freq=freq, ratio=ratio, index=index)
		self.out = _livelily_output_(self.sumosc, self.adsr)
		return self.out
	def setFreq(self, freq):
		self.sumosc.setFreq(freq)
	def setAmp(self, amp):
		if amp > 0:
			self.adsr.mul = amp
			self.adsr.play()
		else:
			self.adsr.stop())PY"},
	{"supersaw", R"PY(@pyoObj
class SuperSawSynth:
	def build(self, freq=440, amp=0.5, detune=0.5, bal=0.7):
		self.adsr = Adsr(mul=amp)
		self.supersaw = SuperSaw(freq=freq, detune=detune, bal=bal)
		self.out = _livelily_output_(self.supersaw, self.adsr)
		return self.out
	def setFreq(self, freq):
		self.supersaw.setFreq(freq)
	def setAmp(self, amp):
		if amp > 0:
			self.adsr.mul = amp
			self.adsr.play()
		else:
			self.adsr.stop())PY"},
	{"samp", R"PY(@pyoObj
class SampPlayer:
	def build(self, path=None):
		self.snd_tab = SndTable(path, chnl=0)
		self.dur = self.snd_tab.getDur()
		self.trig = Trig()
		# silent until a note sets its amplitude (see setAmp()), as the Trig fires once when the stack starts its objects
		self.trigenv = TrigEnv(self.trig, self.snd_tab, self.dur, mul=0)
		# the output is returned, and played with .out() on the object, like the other classes
		# (an attribute called out would replace the out() method of the object), and goes to the Mixer of the stacks
		self.output = Sig(self.trigenv)
		return self.output
	def setSound(self, path):
		self.snd_tab.setSound(path)
		self.trigenv.setDur(self.snd_tab.getDur())
	def setFreq(self, freq):
		# a sound file has no frequency, this method is here so that all the classes can be used in the same way
		pass
	def setAmp(self, amp):
		# like the envelopes of the other classes, an amplitude greater than 0 starts the sound
		self.trigenv.mul = amp
		if amp > 0:
			self.trig.play()
	def trigger(self):
		# plays the sound from its beginning (a method called play() would replace play() of the object)
		self.trig.play())PY"},
	// filters and effects take the output of the classes before them in the stack of an instrument (see \instname.stack) as input
	// and have no setFreq() and setAmp(), which the stack passes to the signal generators only
	// a parameter of build() becomes a control (a Sig), so the parameters of Pyo that take a number only, or are set when the object
	// is made (e.g. maxdelay), are left out of build(), and those that can be set are attributes of the object, set with a number
	// the object a class returns can't be named after a parameter of build(), which @pyoObj makes a property of the class
	// filters (https://belangeo.github.io/pyo/api/classes/filters.html)
	{"lowpass", R"PY(@pyoObj
class LowpassFilter:
	def build(self, input, freq=1000):
		self.butlp = ButLP(input, freq=freq)
		return self.butlp)PY"},
	{"highpass", R"PY(@pyoObj
class HighpassFilter:
	def build(self, input, freq=1000):
		self.buthp = ButHP(input, freq=freq)
		return self.buthp)PY"},
	{"bandpass", R"PY(@pyoObj
class BandpassFilter:
	def build(self, input, freq=1000, q=1):
		self.butbp = ButBP(input, freq=freq, q=q)
		return self.butbp)PY"},
	{"moog", R"PY(@pyoObj
class MoogFilter:
	def build(self, input, freq=1000, res=0):
		self.mooglp = MoogLP(input, freq=freq, res=res)
		return self.mooglp)PY"},
	{"phaser", R"PY(@pyoObj
class PhaserFilter:
	def build(self, input, freq=1000, spread=1.1, q=10, feedback=0):
		# the number of its notches (num) is set when it is made
		self.phaser = Phaser(input, freq=freq, spread=spread, q=q, feedback=feedback, num=8)
		return self.phaser)PY"},
	{"reson", R"PY(@pyoObj
class ResonFilter:
	def build(self, input, freq=1000, q=1):
		self.reson = Reson(input, freq=freq, q=q)
		return self.reson)PY"},
	// effects (https://belangeo.github.io/pyo/api/classes/effects.html), without SDelay and Delay1
	{"allpasswg", R"PY(@pyoObj
class AllpassWGEffect:
	def build(self, input, freq=100, feed=0.95, detune=0.5):
		# the lowest frequency it can be tuned to (minfreq) is set when it is made
		self.allpasswg = AllpassWG(input, freq=freq, feed=feed, detune=detune, minfreq=20)
		return self.allpasswg)PY"},
	{"chorus", R"PY(@pyoObj
class ChorusEffect:
	def build(self, input, depth=1, feedback=0.25, bal=0.5):
		self.chorus = Chorus(input, depth=depth, feedback=feedback, bal=bal)
		return self.chorus)PY"},
	{"convolve", R"PY(@pyoObj
class ConvolveEffect:
	def build(self, input, path=None):
		# the impulse response is a sound file, given when it is stacked (e.g. \instname.stack sineloop convolve "ir.wav")
		# its convolution is direct, so its cost grows with the length of the file, which should be short (a few thousand samples)
		self.impulse = SndTable(path, chnl=0)
		self.convolve = Convolve(input, self.impulse, size=self.impulse.getSize())
		return self.convolve)PY"},
	{"delay", R"PY(@pyoObj
class DelayEffect:
	def build(self, input, delay=0.25, feedback=0):
		# its longest delay (maxdelay) is set when it is made
		self.delayline = Delay(input, delay=delay, feedback=feedback, maxdelay=5)
		return self.delayline)PY"},
	{"disto", R"PY(@pyoObj
class DistoEffect:
	def build(self, input, drive=0.75, slope=0.5):
		self.disto = Disto(input, drive=drive, slope=slope)
		return self.disto)PY"},
	{"freeverb", R"PY(@pyoObj
class FreeverbEffect:
	def build(self, input, size=0.5, damp=0.5, bal=0.5):
		self.freeverb = Freeverb(input, size=size, damp=damp, bal=bal)
		return self.freeverb)PY"},
	{"freqshift", R"PY(@pyoObj
class FreqShiftEffect:
	def build(self, input, shift=100):
		self.freqshift = FreqShift(input, shift=shift)
		return self.freqshift)PY"},
	{"harmonizer", R"PY(@pyoObj
class HarmonizerEffect:
	def build(self, input, transpo=-7.0, feedback=0):
		# its window (winsize) takes a number only, so it is set as an attribute, not a control
		self.harmonizer = Harmonizer(input, transpo=transpo, feedback=feedback)
		return self.harmonizer)PY"},
	{"smoothdel", R"PY(@pyoObj
class SmoothDelayEffect:
	def build(self, input, delay=0.25, feedback=0):
		# its crossfade takes a number only, and its longest delay (maxdelay) is set when it is made
		self.smoothdelay = SmoothDelay(input, delay=delay, feedback=feedback, maxdelay=5)
		return self.smoothdelay)PY"},
	{"waveguide", R"PY(@pyoObj
class WaveguideEffect:
	def build(self, input, freq=100, dur=10):
		# the lowest frequency it can be tuned to (minfreq) is set when it is made
		self.waveguide = Waveguide(input, freq=freq, dur=dur, minfreq=20)
		return self.waveguide)PY"},
	{"wgverb", R"PY(@pyoObj
class WGVerbEffect:
	def build(self, input, feedback=0.5, cutoff=5000, bal=0.5):
		self.wgverb = WGVerb(input, feedback=feedback, cutoff=cutoff, bal=bal)
		return self.wgverb)PY"}
};

// the stack of Pyo objects of an instrument (see \instname.stack), a Python object named after the instrument
// its signal generators are mixed, and go through its filters and effects in their order, and the last one, summed to one channel
// goes into the Mixer of all the stacks, under the name of the instrument, which plays to the outputs of the audio (limited by LiveLily)
// (_livelily_outs_, which LiveLily sets): from both speakers at equal power, or from one of them (see \instname.pan)
// the sequencer calls setFreq(), setAmp(), and play() (for rhythm staffs) on it, as on an object of \instname.sendto python
// which it passes to the generators, and sets the attributes that follow the note (e.g. \instname.lowpass freq {\div note 2})
// the attributes of a stage are those of the object its class returns (e.g. the ButLP of LowpassFilter), which can be set
// with a number, except those connected to another Pyo object (e.g. mul, connected to an envelope, and input), apart from the controls
// that @pyoObj makes of the parameters of build() (e.g. freq, a Sig), which are set like the others
// the functions called by LiveLily answer with what LiveLily needs, or with an error that starts with "error: "
const char* pyoStackHelpers = R"PY(
import inspect as _livelily_inspect_
import math as _livelily_math_

def _livelily_play_(obj, out):
	# a signal generator's own play() and out() would start its envelope (a note), so its objects are started without it
	# and its envelope starts with setAmp(), as with \instname.sendto python
	if getattr(obj, "_gated", None):
		for o in obj._internal:
			o.play()
		(PyoObject.out if out else PyoObject.play)(obj)
	elif out:
		obj.out()
	else:
		obj.play()

_livelily_mixer_ = None
_livelily_outputs_ = None

def _livelily_the_mixer_():
	# the Mixer of the stacks, which plays to the outputs, where LiveLily limits all that plays (pyo, the SoundFonts, and the
	# click track) and sets its overall volume (see limiter.h and \score.volume)
	global _livelily_mixer_, _livelily_outputs_
	if _livelily_mixer_ is None:
		outs = max(1, _livelily_outs_)
		_livelily_mixer_ = Mixer(outs=outs, chnls=1, time=0.025)
		# the outputs of a Mixer are lists of its streams, which a Sig makes objects of
		_livelily_outputs_ = [Sig(_livelily_mixer_[i]).out(chnl=i) for i in range(outs)]
	return _livelily_mixer_

class _LiveLilyOutput(PyoObject):
	# the output of a tone generator (e.g. Sine): its signal through the envelope of its class (env), out of a Sig, so that its mul and add
	# are its own, after the envelope, which play() and the notes start as before; its attributes are those of its source (e.g. the
	# freq and phase of the Sine), forwarded to it by a subclass made for the class of the source (see _livelily_output_()), and mul and add
	# the signal can be another object, made from the source (e.g. the Phasor of sawtooth, scaled to -1 to 1)
	def __init__(self, source, env=1, signal=None, mul=1, add=0):
		PyoObject.__init__(self, mul, add)
		self._source = source
		self._signal = source if signal is None else signal
		# the envelope in a Sig of its own, whose value a recording replaces (see _envelope)
		self._gain = Sig(env)
		self._out = Sig(self._signal * self._gain, mul=mul, add=add)
		self._inner = [source, self._gain, self._out] + ([] if signal is None else [signal])
		self._base_objs = self._out.getBaseObjects()
	def play(self, dur=0, delay=0):
		for o in self._inner:
			o.play(dur, delay)
		return PyoObject.play(self, dur, delay)
	def stop(self, wait=0):
		for o in self._inner:
			o.stop(wait)
		return PyoObject.stop(self, wait)
	def out(self, chnl=0, inc=1, dur=0, delay=0):
		for o in self._inner:
			o.play(dur, delay)
		return PyoObject.out(self, chnl, inc, dur, delay)
	# the envelope, which a recording of a ugen replaces with its amplitude (see _livelily_ugen_record_())
	# (an underscore keeps it out of the attributes of a stage)
	@property
	def _envelope(self):
		return self._gain.value
	@_envelope.setter
	def _envelope(self, x):
		self._gain.value = x

_livelily_output_classes_ = {}

def _livelily_output_(source, env, signal=None):
	# the output of a tone generator, with the attributes of its source (the properties it can set, apart from its mul and add)
	cls = _livelily_output_classes_.get(type(source))
	if cls is None:
		attributes = {}
		for klass in type(source).__mro__:
			for name, value in vars(klass).items():
				if name.startswith("_") or name in ("mul", "add") or name in attributes or not isinstance(value, property) or value.fset is None:
					continue
				attributes[name] = property(lambda self, n=name: getattr(self._source, n), lambda self, x, n=name: setattr(self._source, n, x))
		cls = type("_LiveLilyOutput" + type(source).__name__, (_LiveLilyOutput,), attributes)
		_livelily_output_classes_[type(source)] = cls
	return cls(source, env, signal)

def _livelily_connected_(value, controls):
	# connected to a Pyo object other than a control of the class (see @pyoObj, which keeps them in _sigs)
	values = value if isinstance(value, (list, tuple)) else [value]
	return any(isinstance(v, (PyoObject, PyoTableObject)) and id(v) not in controls for v in values)

class _LiveLilyStack:
	# voices: the most notes it plays at once (e.g. \instname.stack sineloop 3), each a stream of its generators, which have a list of
	# frequencies (e.g. freq=[440, 440, 440]); the voices without a note are silent, with a gain per voice (gains) that follows the notes
	def __init__(self, name, voices):
		self.name = name
		self.voices = max(1, voices)
		self.gains = SigTo([1.0] + [0.0] * (self.voices - 1), time=0.005) if self.voices > 1 else None
		# the first voice only, for a generator with one stream (see route())
		self.first = Sig([1.0] + [0.0] * (self.voices - 1)) if self.voices > 1 else None
		self.voiced = []
		self.stages = []
		self.follow = {}
		self.mix = None
		self.output = None
		self.mono = None
		# its position between its two outputs, and its outputs (see setPan() and setOut())
		self.pan = 0
		self.out = 0
		# a control that moves where it plays (see setPanSource()), its gains for the left and the right, and its parts in the Mixer
		self.panSource = None
		self.panGains = None
		self.panParts = None
		self.panMono = None
		# the gain of its level (see setLevel())
		self.level = 1.0
		# whether its objects play: a stack of an instrument always plays, and a ugen when it is played (see _LiveLilyUgen)
		self.running = True
		# the envelopes its attributes are set to, by stage and attribute (see setEnv()), and how they were set, for its twin
		# in the monitor (see _livelily_stack_twin_())
		self.envs = {}
		self.envSpecs = {}

	def setPan(self, pan):
		# its position between its two outputs, from -1 (left) to 1 (right)
		self.clearPanSource()
		self.pan = pan
		self.applyPan()

	def setOut(self, out):
		# its outputs: 0 for the first two, -a for the outputs a and a + 1 (from 1), or a for the output a alone
		self.out = out
		self.applyPan()

	def setPanSource(self, control):
		# where it plays moved by the signal of a ugen (see _LiveLilyControl), between the first two outputs, at equal power
		# (-1 is left, 0 the center, and 1 right)
		self.clearPanSource()
		self.panSource = control
		control.listeners.append(self)
		position = Clip((control.signal + 1) * 0.5, 0, 1)
		self.panGains = [Cos(position * 1.5707963267948966), Sin(position * 1.5707963267948966)]
		self.pan = 0
		self.applyPan()

	def clearPanSource(self):
		self.removePanParts()
		if self.panSource is not None and self in self.panSource.listeners:
			self.panSource.listeners.remove(self)
		self.panSource = None
		self.panGains = None

	def removePanParts(self):
		# the left and right parts of the stack in the Mixer, moved by the control (see applyPan())
		if self.panParts is not None:
			mixer = _livelily_the_mixer_()
			mixer.delInput(self.name + "~left")
			mixer.delInput(self.name + "~right")
			self.panParts = None
			self.panMono = None

	def setLevel(self, level):
		# its level, from 0 to 127, as MIDI controller 7 sets the level of a SoundFont (see \instname.level), with the same curve
		# 100 leaves it as it is, 50 is 12 dB lower, and 127 4 dB higher
		self.level = (max(0, min(127, level)) / 100.0) ** 2
		self.applyPan()

	def outChannels(self, outs):
		# the outputs it plays from, from 0, from its destination (see setOut()): two (its left and right), or one
		# a destination the Mixer doesn't have plays from the first two, and a mono output from its only one
		if outs < 2:
			return [0]
		if self.out > 0:
			return [self.out - 1] if self.out <= outs else [0, 1]
		first = 1 if self.out == 0 else -self.out
		return [first - 1, first] if first + 1 <= outs else [0, 1]

	def applyPan(self):
		# where it plays, its position between its two outputs, and its level (see setLevel()), as the levels of this input of the Mixer:
		# two outputs at equal power at its position (-1 left, 0 the center, 1 right), or one output alone
		if self.mono is None:
			return
		mixer = _livelily_the_mixer_()
		outs = max(1, _livelily_outs_)
		channels = self.outChannels(outs)
		def setAmps(name, amps):
			for out in range(outs):
				mixer.setAmp(name, out, amps.get(out, 0))
		if self.panSource is not None and len(channels) == 2:
			# moved by a control: its left part to its left output and its right part to its right output, and itself nowhere
			if self.panMono is not self.mono:
				self.removePanParts()
				self.panParts = [self.mono * self.panGains[0], self.mono * self.panGains[1]]
				mixer.addInput(self.name + "~left", self.panParts[0])
				mixer.addInput(self.name + "~right", self.panParts[1])
				self.panMono = self.mono
			setAmps(self.name, {})
			setAmps(self.name + "~left", {channels[0]: self.level})
			setAmps(self.name + "~right", {channels[1]: self.level})
			return
		self.removePanParts()
		if len(channels) == 2:
			angle = (max(-1.0, min(1.0, self.pan)) + 1.0) * 0.7853981633974483
			setAmps(self.name, {channels[0]: _livelily_math_.cos(angle) * self.level, channels[1]: _livelily_math_.sin(angle) * self.level})
		else:
			setAmps(self.name, {channels[0]: self.level})

	def stage(self, name):
		for stage in self.stages:
			if stage["name"] == name:
				return stage
		raise KeyError("no stage called " + name)

	def hasSource(self):
		return any(s["generator"] for s in self.stages)

	def removeStage(self, name):
		# a stage taken out of the stack (see \instname.remove), silent at once, and the stack routed without it; the answer is
		# source if the stack has a tone generator still, nosource if it has filters and effects without one, or empty
		stage = self.stage(name)
		_livelily_halt_(stage["obj"])
		self.stages.remove(stage)
		for key in [k for k in self.follow if k[0] == name]:
			del self.follow[key]
		for key in [k for k in self.envs if k[0] == name]:
			del self.envs[key]
		self.route()
		if not self.stages:
			return "empty"
		return "source" if self.hasSource() else "nosource"

	def add(self, name, cls, inner, path=None):
		# a filter or an effect takes an input, which its class has without a default value
		params = _livelily_inspect_.signature(cls).parameters
		takesInput = any(p.default is p.empty and p.kind == p.POSITIONAL_OR_KEYWORD for p in params.values())
		if path is not None:
			# a class that loads a file (e.g. samp, or the impulse response of convolve), which is given when it is stacked
			obj = cls(Sig([0.0] * self.voices), path=path) if takesInput else cls(path=path)
		elif takesInput:
			# as many streams as the voices, as an object keeps the streams it is made with
			obj = cls(Sig([0.0] * self.voices))
		elif self.voices > 1 and "freq" in params:
			# a stream for every voice
			obj = cls(freq=[float(params["freq"].default)] * self.voices)
		else:
			obj = cls()
		# with its class, its path, and the name of its inner object, for a copy of the stack (see _livelily_ugen_record_())
		stage = {"name": name, "obj": obj, "inner": getattr(obj, inner), "generator": not takesInput, "cls": cls, "path": path, "innerName": inner}
		self.stages.append(stage)
		self.route()
		return self.attributes(stage)

	def attributes(self, stage):
		controls = set(id(c) for c in getattr(stage["obj"], "_sigs", {}).values())
		names = set()
		for klass in type(stage["inner"]).__mro__:
			for name, value in vars(klass).items():
				if name.startswith("_") or not isinstance(value, property) or value.fset is None:
					continue
				try:
					if _livelily_connected_(getattr(stage["inner"], name), controls):
						continue
				except Exception:
					continue
				names.add(name)
		return sorted(names)

	def route(self):
		generators = [s["obj"] for s in self.stages if s["generator"]]
		if self.running:
			for g in generators:
				_livelily_play_(g, False)
		# with more voices, the streams of the generators by the gains of the voices, so that the voices without a note are silent
		# a generator without frequencies (e.g. samp, noise) has one stream, which goes to the first voice only, as the effects after it
		# have a stream for every voice, and would otherwise copy it into all of them, which sounds as loud as the number of voices
		if self.gains is None:
			self.voiced = generators
		else:
			self.voiced = [g * self.gains if len(g) == self.voices else g * self.first for g in generators]
		last = None
		if len(self.voiced) == 1:
			last = self.voiced[0]
		elif self.voiced:
			self.mix = sum(self.voiced[1:], self.voiced[0])
			last = self.mix
		elif any(not s["generator"] for s in self.stages):
			# filters and effects without a tone generator (see removeStage()) process silence, until one is added
			if getattr(self, "silence", None) is None:
				self.silence = Sig(0)
			last = self.silence
		for s in self.stages:
			if not s["generator"]:
				if last is not None:
					s["obj"].set("input", last)
				last = s["obj"]
		if last is not self.output:
			# the last stage goes into the Mixer, in place of the one before it, summed to one channel (e.g. the notes of a chord)
			mixer = _livelily_the_mixer_()
			if self.mono is not None:
				mixer.delInput(self.name)
				self.mono = None
			if last is not None:
				if self.running:
					_livelily_play_(last, False)
				self.mono = Mix(last, voices=1)
				if not self.running:
					self.mono.stop()
				mixer.addInput(self.name, self.mono)
				self.applyPan()
			self.output = last

	def setFreq(self, freq):
		if self.gains is not None:
			# the notes of a chord to the first voices, the others silent, at the last note, so that they don't sound if their gain
			# is still fading, and the notes that don't fit in the voices left out
			notes = list(freq) if isinstance(freq, (list, tuple)) else [freq]
			notes = notes[:self.voices] or [440.0]
			played = len(notes)
			freq = notes + [notes[-1]] * (self.voices - played)
			self.gains.value = [1.0] * played + [0.0] * (self.voices - played)
		for s in self.stages:
			if s["generator"]:
				s["obj"].setFreq(freq)
		for (name, attr), function in self.follow.items():
			value = [function(f) for f in freq] if isinstance(freq, list) else function(freq)
			setattr(self.stage(name)["inner"], attr, value)

	def setAmp(self, amp):
		for s in self.stages:
			if s["generator"]:
				s["obj"].setAmp(amp)

	def play(self, *args):
		for s in self.stages:
			if s["generator"]:
				s["obj"].play()

	def set(self, name, attr, value):
		self.follow.pop((name, attr), None)
		self.envs.pop((name, attr), None)
		setattr(self.stage(name)["inner"], attr, value)

	def setEnv(self, name, attr, expression, envNames, copy):
		# an attribute that follows envelopes (see \env), alone or in arithmetic of LiveLily (e.g. \mult \myenv 8 is the expression myenv*8,
		# which LiveLily has checked has only the names of envelopes, numbers, + - * /, and brackets): a ugen takes the envelopes
		# themselves, which are started on their own, and an instrument copies of them, which every note starts, lasting as long as
		# the note (see triggerEnvs())
		envs = {}
		for envName in envNames:
			env = globals()[envName]
			envs[envName] = env.copy() if copy else env
		value = eval(compile(expression, "<livelily>", "eval"), {"__builtins__": {}}, envs)
		self.follow.pop((name, attr), None)
		self.envs[(name, attr)] = list(envs.values())
		self.envSpecs[(name, attr)] = (expression, envNames, copy)
		setattr(self.stage(name)["inner"], attr, value)

	def triggerEnvs(self, dur):
		# the envelopes of a note of an instrument, of its duration in seconds
		for envs in self.envs.values():
			for env in envs:
				env.playFor(dur)

	def remove(self):
		# when it is made again, or the session is cleared: silent at once, and out of the Mixer
		self.running = False
		for s in self.stages:
			_livelily_halt_(s["obj"])
		self.removePanParts()
		if self.mono is not None:
			self.mono.stop()
			_livelily_the_mixer_().delInput(self.name)
			self.mono = None

	def followNote(self, name, attr, expression):
		# arithmetic of the note's frequency (e.g. \div note 2 is (note/2)), which LiveLily has checked has only numbers, note, and arithmetic
		self.envs.pop((name, attr), None)
		code = compile(expression, "<livelily>", "eval")
		self.follow[(name, attr)] = lambda note, code=code: eval(code, {"__builtins__": {}}, {"note": note})

def _livelily_halt_(obj):
	# stops an object of a class of LiveLily at once, with its envelope and the objects inside it, without a release
	for o in getattr(obj, "_internal", []) + getattr(obj, "_gated", []):
		o.stop()
	PyoObject.stop(obj)

class _LiveLilyUgen(_LiveLilyStack):
	# a stack of \ugen, which no instrument plays: it is made stopped, and play() starts it, its generators at the amplitude
	# of their classes, and stop() releases its generators, while its effects go on, so that the tails of reverbs and delays sound
	def __init__(self, name):
		_LiveLilyStack.__init__(self, name, 1)
		self.running = False
		# the amplitude of its tone generators (see setAmp()), the whole range of the audio by default
		self.amp = 1.0

	def add(self, name, cls, inner, path=None):
		# a stage added while it plays plays at once (see \ugenname.stack), and otherwise it waits for play()
		attributes = _LiveLilyStack.add(self, name, cls, inner, path)
		stage = self.stages[-1]
		if not self.running:
			_livelily_halt_(stage["obj"])
		elif stage["generator"]:
			self.startGenerator(stage)
		else:
			stage["obj"].play()
		# its control, if it moves where something plays, is made again with the new stack (see _LiveLilyControl)
		control = _livelily_controls_.get(self.name)
		if control is not None:
			control.attach()
		return attributes

	def set(self, name, attr, value):
		_LiveLilyStack.set(self, name, attr, value)
		control = _livelily_controls_.get(self.name)
		if control is not None:
			control.set(name, attr, value)

	def removeStage(self, name):
		answer = _LiveLilyStack.removeStage(self, name)
		control = _livelily_controls_.get(self.name)
		if control is not None:
			control.attach()
		return answer

	def setEnv(self, name, attr, expression, envNames, copy):
		_LiveLilyStack.setEnv(self, name, attr, expression, envNames, copy)
		control = _livelily_controls_.get(self.name)
		if control is not None:
			control.set(name, attr, getattr(self.stage(name)["inner"], attr))

	def startGenerator(self, stage):
		# its envelope starts at the amplitude of the ugen
		stage["obj"].play()
		stage["obj"].setAmp(self.amp)

	def play(self, *args):
		self.running = True
		for s in self.stages:
			if not s["generator"]:
				s["obj"].play()
		if self.mono is not None:
			self.mono.play()
		for s in self.stages:
			if s["generator"]:
				self.startGenerator(s)
		return self

	def setAmp(self, amp):
		# the amplitude of its tone generators, the level of their envelopes, which changes without starting them again
		# (of a sound file, samp, its TrigEnv), but an amplitude after 0 starts them, as 0 releases them
		was = self.amp
		self.amp = amp
		control = _livelily_controls_.get(self.name)
		if control is not None:
			control.setAmp(amp)
		for s in self.stages:
			if not s["generator"]:
				continue
			env = getattr(s["obj"], "adsr", None) or getattr(s["obj"], "trigenv", None)
			if self.running and (env is None or was == 0 or amp == 0):
				s["obj"].setAmp(amp)
			elif env is not None:
				env.mul = amp
		return self

	def stop(self, *args):
		self.running = False
		for s in self.stages:
			if s["generator"]:
				s["obj"].stop()
		return self

def _livelily_copy_amp_(obj, inner, amp):
	# a tone generator of a copy of a ugen at an amplitude, without its envelope
	if isinstance(inner, _LiveLilyOutput):
		# the tone generators have their envelope before the Sig of their output (see _LiveLilyOutput)
		inner._envelope = amp
	elif getattr(obj, "adsr", None) is not None:
		inner.mul = amp
	else:
		# a sound file, from its start
		obj.setAmp(amp)

def _livelily_ugen_copy_(ugen):
	# a copy of the stack of a ugen (its classes, files, and the values of their attributes), made at once, so that its tone generators
	# start at phase 0, without their envelopes, at the amplitude of the ugen, which goes nowhere: all its objects, its stages (the name
	# of the stage, whether it is a tone generator, and the copies of its object and of its inner object), and the last of its objects
	objects = []
	stages = []
	def copyAttributes(stage, obj):
		inner = getattr(obj, stage["innerName"])
		for attr in ugen.attributes(stage):
			try:
				setattr(inner, attr, getattr(stage["inner"], attr))
			except Exception:
				pass
		return inner
	# the tone generators, mixed, as in the stack (see route()), and then the filters and effects in order, each made with its input
	# (set() of a class crossfades to a new input, which would fade in the waveform)
	generators = []
	for stage in ugen.stages:
		if not stage["generator"]:
			continue
		cls, path = stage["cls"], stage["path"]
		obj = cls(path=path) if path is not None else cls()
		inner = copyAttributes(stage, obj)
		obj.play()
		_livelily_copy_amp_(obj, inner, ugen.amp)
		generators.append(obj)
		objects.append(obj)
		stages.append((stage["name"], True, obj, inner))
	if not generators:
		raise ValueError(ugen.name + " has no tone generator")
	last = generators[0] if len(generators) == 1 else sum(generators[1:], generators[0])
	objects.append(last)
	for stage in ugen.stages:
		if stage["generator"]:
			continue
		cls, path = stage["cls"], stage["path"]
		obj = cls(last, path=path) if path is not None else cls(last)
		inner = copyAttributes(stage, obj)
		obj.play()
		objects.append(obj)
		stages.append((stage["name"], False, obj, inner))
		last = obj
	return (objects, stages, last)

def _livelily_stop_copy_(objects):
	for o in objects:
		_livelily_halt_(o) if hasattr(o, "_internal") else o.stop()

def _livelily_ugen_record_(ugen, table):
	# the waveform of a ugen recorded into a table, intact: a copy of its stack (see _livelily_ugen_copy_()), which plays only into the
	# table, never to the speakers, whether the ugen plays or not, and is removed when the table is full
	objects, stages, last = _livelily_ugen_copy_(ugen)
	rec = TableRec(last, table)
	rec.play()
	end = CallAfter(lambda: _livelily_stop_copy_(objects), table.getDur() + 0.05)
	return (rec, objects, end)

# the controls of the ugens that move where stacks and SoundFonts play (see \instname.pan), by the names of the ugens
_livelily_controls_ = {}

class _LiveLilyControl:
	# a copy of a ugen that runs all the time, never heard (see _livelily_ugen_copy_()), whose signal, one stream, moves where stacks
	# and SoundFonts play: -1 is left, 0 the center, and 1 right (see _LiveLilyStack.setPanSource()); it follows the attributes and
	# the amplitude of the ugen, and is made again when its stack changes, or the ugen is made again, when the stacks it moves
	# (its listeners) take its new signal
	def __init__(self, name):
		self.name = name
		self.objects = []
		self.stages = []
		self.signal = Sig(0)
		self.listeners = []
		self.attach()

	def attach(self):
		old = self.objects
		ugen = globals().get(self.name)
		if isinstance(ugen, _LiveLilyUgen) and any(s["generator"] for s in ugen.stages):
			self.objects, self.stages, last = _livelily_ugen_copy_(ugen)
			self.signal = Mix(last, voices=1)
			self.objects.append(self.signal)
		else:
			self.objects, self.stages = [], []
			self.signal = Sig(0)
		for stack in list(self.listeners):
			stack.setPanSource(self)
		_livelily_stop_copy_(old)

	def set(self, name, attr, value):
		for stageName, generator, obj, inner in self.stages:
			if stageName == name:
				try:
					setattr(inner, attr, value)
				except Exception:
					pass

	def setAmp(self, amp):
		for stageName, generator, obj, inner in self.stages:
			if generator:
				_livelily_copy_amp_(obj, inner, amp)

def _livelily_control_(name):
	# the control of a ugen, made the first time it is asked for
	control = _livelily_controls_.get(name)
	if control is None:
		if not isinstance(globals().get(name), _LiveLilyUgen):
			raise ValueError(name + " is not a ugen")
		control = _LiveLilyControl(name)
		_livelily_controls_[name] = control
	return control

def _livelily_control_value_(name):
	# the value of the signal of the control of a ugen, for the pan of a SoundFont, which LiveLily sets in every frame
	try:
		return repr(float(_livelily_control_(name).signal.get()))
	except Exception as e:
		return "error: " + str(e)

def _livelily_stack_panugen_(name, ugen):
	try:
		_livelily_stack_(name).setPanSource(_livelily_control_(ugen))
		return ""
	except Exception as e:
		return "error: " + str(e)

def _livelily_ugen_add_(name, stage, cls, inner, path=None):
	try:
		ugen = globals().get(name)
		if not isinstance(ugen, _LiveLilyUgen):
			ugen = _LiveLilyUgen(name)
			globals()[name] = ugen
		return "\n".join(ugen.add(stage, cls, inner, path))
	except Exception as e:
		return "error: " + str(e)

def _livelily_ugen_remove_(name):
	try:
		ugen = globals().get(name)
		if isinstance(ugen, _LiveLilyUgen):
			ugen.remove()
			del globals()[name]
		# a control of the ugen goes silent, until the ugen has a stack again (see _LiveLilyControl)
		control = _livelily_controls_.get(name)
		if control is not None:
			control.attach()
		return ""
	except Exception as e:
		return "error: " + str(e)

def _livelily_stack_remove_(name):
	# the stack of an instrument made again (see \instname.ugen)
	try:
		stack = globals().get(name)
		if isinstance(stack, _LiveLilyStack):
			stack.remove()
			del globals()[name]
		return ""
	except Exception as e:
		return "error: " + str(e)

def _livelily_ugen_rec_(name, table):
	try:
		_livelily_stop_rec_(table)
		_livelily_recs_[table] = _livelily_ugen_record_(globals()[name], globals()[table])
		return ""
	except Exception as e:
		return "error: " + str(e)

def _livelily_ugen_freq_(name):
	# the frequency of the first tone generator of a ugen, a number, for the length of a number of its cycles
	try:
		for s in globals()[name].stages:
			if s["generator"]:
				if not hasattr(s["inner"], "freq"):
					return "error: " + s["name"] + " has no frequency"
				freq = s["inner"].freq
				# a frequency that hasn't been set is the control of its class, a Sig of its default value (e.g. 440)
				if isinstance(freq, Sig):
					freq = freq.value
				if isinstance(freq, (list, tuple)):
					freq = freq[0]
				if isinstance(freq, (int, float)) and freq > 0:
					return repr(float(freq))
				return "error: the frequency of " + s["name"] + " is not a number"
		return "error: it has no tone generator"
	except Exception as e:
		return "error: " + str(e)

def _livelily_ugen_amp_(name, amp):
	try:
		globals()[name].setAmp(amp)
		return ""
	except Exception as e:
		return "error: " + str(e)

def _livelily_ugen_play_(name, play):
	try:
		ugen = globals()[name]
		ugen.play() if play else ugen.stop()
		return ""
	except Exception as e:
		return "error: " + str(e)

class _LiveLilyEnv(PyoObject):
	# an envelope of \env, a Pyo object that other Pyo objects can take (e.g. Sine(mul=myenv)), which lasts dur seconds from play()
	# adsr is an Adsr, and the others a table read by a TrigEnv: ahdsr, hadsr, and hahdsr are made of a LinTable, and linenv, expenv, and
	# logenv of a LinTable, an ExpTable, and a LogTable; the breakpoints are percentages of dur (see shapePoints()), and of the amplitude for the sustain
	# a new shape (setShape()) and duration (setDur()) change the objects it has, so that the objects that take it follow it
	SIZE = 8192

	def __init__(self, kind, points, dur=1.0):
		PyoObject.__init__(self)
		self._kind = kind
		self._dur = dur
		self._points = list(points)
		# the copies of it that instruments play (see copy()), which follow its shape and its range
		self._copies = []
		# the values its shape goes between, 0 and 1 by default (see setRange())
		self._range = (0.0, 1.0)
		if kind == "adsr":
			self._env = Adsr(dur=dur)
			self.applyAdsr()
		else:
			self._trig = Trig()
			self._trig.stop()
			table = {"expenv": ExpTable, "logenv": LogTable}.get(kind, LinTable)
			self._table = table(self.tablePoints(), size=self.SIZE)
			self._env = TrigEnv(self._trig, self._table, dur=dur)
		self._base_objs = self._env.getBaseObjects()

	def setRange(self, low, high):
		# a value of its shape from 0 to 1 goes from low to high (e.g. 0 to 1 of an adsr to 200 to 2000 Hz of a filter)
		self._range = (low, high)
		self._env.mul = high - low
		self._env.add = low
		for c in self._copies:
			c.setRange(low, high)

	def tablePoints(self):
		# the breakpoints as pairs of a percentage of the duration and a value, and as pairs of an index of the table and a value
		p = self._points
		if self._kind == "ahdsr":
			pairs = [(0, 0), (p[0], 1), (p[1], 1), (p[2], p[3] / 100.0), (p[4], p[3] / 100.0), (100, 0)]
		elif self._kind == "hadsr":
			pairs = [(0, 0), (p[0], 0), (p[1], 1), (p[2], p[3] / 100.0), (p[4], p[3] / 100.0), (100, 0)]
		elif self._kind == "hahdsr":
			pairs = [(0, 0), (p[0], 0), (p[1], 1), (p[2], 1), (p[3], p[4] / 100.0), (p[5], p[4] / 100.0), (100, 0)]
		else:
			pairs = [(p[i], p[i + 1]) for i in range(0, len(p), 2)]
		return [(int(round(pct / 100.0 * (self.SIZE - 1))), float(value)) for pct, value in pairs]

	def applyAdsr(self):
		# attack until the first percentage, decay until the second, the sustain level, and the release from the fourth to the end
		a, d, s, r = self._points
		self._env.setAttack(a / 100.0 * self._dur)
		self._env.setDecay((d - a) / 100.0 * self._dur)
		self._env.setSustain(s / 100.0)
		self._env.setRelease((100 - r) / 100.0 * self._dur)
		self._env.setDur(self._dur)

	def setShape(self, points):
		self._points = list(points)
		if self._kind == "adsr":
			self.applyAdsr()
		else:
			self._table.replace(self.tablePoints())
		for c in self._copies:
			c.setShape(points)

	def copy(self):
		c = _LiveLilyEnv(self._kind, self._points, self._dur)
		c.setRange(*self._range)
		self._copies.append(c)
		return c

	def playFor(self, dur):
		# started with a duration in seconds, e.g. of a note
		self.setDur(dur)
		return self.play()

	def setDur(self, dur):
		self._dur = dur
		if self._kind == "adsr":
			self.applyAdsr()
		else:
			self._env.setDur(dur)

	def play(self, dur=0, delay=0):
		# starts it from its beginning
		if self._kind == "adsr":
			self._env.play()
		else:
			self._env.play()
			self._trig.play()
		return self

	def stop(self, wait=0):
		# an adsr releases, and a table stops at once
		self._env.stop()
		return self

def _livelily_env_(name, kind, points, dur):
	try:
		globals()[name] = _LiveLilyEnv(kind, points, dur)
		return ""
	except Exception as e:
		return "error: " + str(e)

# the tables of \table, Pyo tables named after them: cos and curve made of pairs of a percentage of the table and a value (as linenv),
# hann a Hann window, and new an empty table of a length in seconds, which records the output of a ugen (see _livelily_ugen_record_())
_LIVELILY_TABLE_SIZE_ = 8192
_livelily_recs_ = {}

def _livelily_stop_rec_(name):
	# a recording into a table that is replaced, or recorded into again, stops, with the copy of the ugen it records
	old = _livelily_recs_.pop(name, None)
	if old is not None:
		rec, objects, end = old
		rec.stop()
		end.stop()
		for o in objects:
			_livelily_halt_(o) if hasattr(o, "_internal") else o.stop()

def _livelily_table_pairs_(points):
	return [(int(round(points[i] / 100.0 * (_LIVELILY_TABLE_SIZE_ - 1))), float(points[i + 1])) for i in range(0, len(points), 2)]

def _livelily_table_(name, kind, points, length):
	try:
		if kind == "new":
			table = NewTable(length)
		elif kind == "hann":
			table = HannTable(size=_LIVELILY_TABLE_SIZE_)
		elif kind == "cos":
			table = CosTable(_livelily_table_pairs_(points), size=_LIVELILY_TABLE_SIZE_)
		else:
			table = CurveTable(_livelily_table_pairs_(points), size=_LIVELILY_TABLE_SIZE_)
		_livelily_stop_rec_(name)
		globals()[name] = table
		return ""
	except Exception as e:
		return "error: " + str(e)

def _livelily_table_shape_(name, points):
	try:
		globals()[name].replace(_livelily_table_pairs_(points))
		return ""
	except Exception as e:
		return "error: " + str(e)

def _livelily_table_call_(name, method, *args):
	try:
		getattr(globals()[name], method)(*args)
		return ""
	except Exception as e:
		return "error: " + str(e)

def _livelily_table_length_(name, seconds):
	# a new table of another length: setLength() of NewTable leaves the size it gives as it was, so its size is set too
	try:
		table = globals()[name]
		table.setLength(seconds)
		table.setSize(max(1, int(round(seconds * table.getSamplingRate()))))
		return ""
	except Exception as e:
		return "error: " + str(e)

def _livelily_table_samples_(name, samples):
	# a new table of a number of samples, at the sampling rate of the server, and its length in milliseconds
	try:
		table = globals()[name]
		rate = table.getSamplingRate()
		table.setLength(samples / rate)
		table.setSize(samples)
		return repr(samples * 1000.0 / rate)
	except Exception as e:
		return "error: " + str(e)

def _livelily_table_len_(name):
	# the number of values of a table (of its first channel)
	try:
		size = globals()[name].getSize()
		if isinstance(size, list):
			size = size[0]
		return str(int(size))
	except Exception as e:
		return "error: " + str(e)

def _livelily_table_get_(name, index):
	# the value at an index of the table, from 1 (its first value) to its length (its last, see _livelily_table_len_())
	try:
		table = globals()[name]
		size = table.getSize()
		if isinstance(size, list):
			size = size[0]
		if index < 1 or index > size:
			return "error: index " + str(index) + " is out of range, the table has " + str(int(size)) + " values, from 1 to " + str(int(size))
		return repr(float(table.get(index - 1)))
	except Exception as e:
		return "error: " + str(e)

def _livelily_stack_env_(name, stage, attr, expression, envNames, copy):
	try:
		_livelily_stack_(name).setEnv(stage, attr, expression, envNames, copy)
		return ""
	except Exception as e:
		return "error: " + str(e)

def _livelily_env_call_(name, method, *args):
	try:
		getattr(globals()[name], method)(*args)
		return ""
	except Exception as e:
		return "error: " + str(e)

def _livelily_stack_(name, voices=1):
	stack = globals().get(name)
	if not isinstance(stack, _LiveLilyStack):
		stack = _LiveLilyStack(name, voices)
		globals()[name] = stack
	return stack

class _LiveLilySoundFont(PyoObject):
	# the sound of the SoundFont of an instrument that goes through its stack (see \instname.stack), which LiveLily renders into two inputs
	# of the server (its left and right, see SoundFontPlayer::render()), mixed to one stream, as a stack is: a tone generator of the stack
	# that the notes of the stack don't play, as the sequencer plays them on the SoundFont, so setFreq() and setAmp() do nothing
	def __init__(self, chnl, mul=1, add=0):
		PyoObject.__init__(self, mul, add)
		self._input = Input(chnl=[chnl, chnl + 1])
		# its left and right summed at 0.85, as a SoundFont with a position (see SoundFontPlayer::monoMix)
		self._mix = Mix(self._input, voices=1, mul=0.85)
		self._inner = [self._input, self._mix]
		self._base_objs = self._mix.getBaseObjects()
	def setFreq(self, freq):
		pass
	def setAmp(self, amp):
		pass
	def play(self, dur=0, delay=0):
		for o in self._inner:
			o.play(dur, delay)
		return PyoObject.play(self, dur, delay)
	def stop(self, wait=0):
		for o in self._inner:
			o.stop(wait)
		return PyoObject.stop(self, wait)
	def out(self, chnl=0, inc=1, dur=0, delay=0):
		for o in self._inner:
			o.play(dur, delay)
		return PyoObject.out(self, chnl, inc, dur, delay)

class _LiveLilyNoAttributes:
	# the inner object of a stage without attributes (see _livelily_stack_soundfont_())
	pass

def _livelily_stack_soundfont_(name, chnl, voices):
	# the SoundFont of an instrument as the first stage of its stack, a tone generator, made with the stack if it has none
	# (see \instname.stack), reading the inputs chnl and chnl + 1 of the server; it has no attributes, as its level is the level of
	# the instrument (see \instname.level)
	try:
		stack = _livelily_stack_(name, voices)
		obj = _LiveLilySoundFont(chnl)
		stage = {"name": "soundfont", "obj": obj, "inner": _LiveLilyNoAttributes(), "generator": True, "cls": None, "path": None, "innerName": None}
		stack.stages.insert(0, stage)
		stack.route()
		return "\n".join(stack.attributes(stage))
	except Exception as e:
		return "error: " + str(e)

def _livelily_stack_add_(name, stage, cls, inner, voices, path=None):
	try:
		return "\n".join(_livelily_stack_(name, voices).add(stage, cls, inner, path))
	except Exception as e:
		return "error: " + str(e)

def _livelily_stack_remove_stage_(name, stage):
	# a stage taken out of the stack of an instrument or a ugen (see _LiveLilyStack.removeStage())
	try:
		return globals()[name].removeStage(stage)
	except Exception as e:
		return "error: " + str(e)

def _livelily_stack_has_source_(name):
	stack = globals().get(name)
	return "1" if isinstance(stack, _LiveLilyStack) and stack.hasSource() else "0"

def _livelily_stack_set_(name, stage, attr, value):
	try:
		_livelily_stack_(name).set(stage, attr, value)
		return ""
	except Exception as e:
		return "error: " + str(e)

def _livelily_stack_twin_(name, twin, out, chnl=-1, voices=0):
	# a copy of the stack of an instrument, which plays its notes in the monitor (see \monitor \barname), made again every time: its
	# classes, files, and the values of their attributes, the attributes that follow the note or envelopes, its level and position,
	# playing to out; a SoundFont in it reads the inputs chnl and chnl + 1 (where the SoundFont of the twin plays)
	# name can also be a ugen, the sound an instrument is monitored with (see \monitor.setup), and voices the most notes the copy plays
	# at once, those of the stack if 0
	try:
		stack = globals()[name]
		old = globals().get(twin)
		if isinstance(old, _LiveLilyStack):
			old.remove()
		copy = _LiveLilyStack(twin, voices if voices > 0 else stack.voices)
		globals()[twin] = copy
		for stage in stack.stages:
			if stage["cls"] is None:
				copy.stages.append({"name": stage["name"], "obj": _LiveLilySoundFont(chnl), "inner": _LiveLilyNoAttributes(), "generator": True,
					"cls": None, "path": None, "innerName": None})
				copy.route()
				continue
			copy.add(stage["name"], stage["cls"], stage["innerName"], stage["path"])
			made = copy.stages[-1]
			for attr in stack.attributes(stage):
				try:
					setattr(made["inner"], attr, getattr(stage["inner"], attr))
				except Exception:
					pass
		copy.follow = dict(stack.follow)
		for key, spec in stack.envSpecs.items():
			if key in stack.envs:
				copy.setEnv(key[0], key[1], spec[0], spec[1], True)
		copy.pan = stack.pan
		copy.level = stack.level
		copy.setOut(out)
		return ""
	except Exception as e:
		return "error: " + str(e)

def _livelily_stack_pan_(name, pan):
	try:
		_livelily_stack_(name).setPan(pan)
		return ""
	except Exception as e:
		return "error: " + str(e)

def _livelily_stack_out_(name, out):
	try:
		_livelily_stack_(name).setOut(out)
		return ""
	except Exception as e:
		return "error: " + str(e)

def _livelily_stack_level_(name, level):
	try:
		_livelily_stack_(name).setLevel(level)
		return ""
	except Exception as e:
		return "error: " + str(e)

def _livelily_stack_follow_(name, stage, attr, expression):
	try:
		_livelily_stack_(name).followNote(stage, attr, expression)
		return ""
	except Exception as e:
		return "error: " + str(e)
)PY";
