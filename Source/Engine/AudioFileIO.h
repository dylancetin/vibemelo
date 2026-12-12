// Reading audio files into vm::AudioData and creating writers. Blocking; any thread.
#pragma once
#include "Core/Analysis/Analysis.h"
#include "Core/Model/Types.h"
#include <juce_audio_formats/juce_audio_formats.h>

namespace vm
{
/** File patterns the importer accepts, for file choosers: "*.wav;*.aif;..." */
juce::String importFileWildcard();

/** Reads a whole audio file (WAV, AIFF, FLAC, OGG, MP3) at its own sample rate and channel count.
    progress may cancel by returning false. Returns null and sets error on failure or cancel. */
std::shared_ptr<AudioData> loadAudioFile (const juce::File&, juce::String& error, const ProgressFn& progress = {});

enum class AudioFileFormat
{
    Wav,  // 16, 24 bit integer or 32 bit float
    Aiff, // 16, 24 bit
    Flac  // 16, 24 bit
};

/** Wav / Aiff / Flac from a file extension; Wav for anything else. */
AudioFileFormat audioFileFormatForExtension (const juce::String& fileNameOrExtension);
juce::String extensionFor (AudioFileFormat);

/** Creates a writer on a new file (an existing file is replaced). bitDepth 32 means float for Wav and is
    reduced to 24 for the other formats. Returns null and sets error on failure. */
std::unique_ptr<juce::AudioFormatWriter> createAudioFileWriter (const juce::File&, AudioFileFormat, double sampleRate,
                                                                int numChannels, int bitDepth, juce::String& error);

/** Convenience: writes a whole AudioData. */
juce::Result writeAudioFile (const juce::File&, const AudioData&, AudioFileFormat = AudioFileFormat::Wav, int bitDepth = 24);
} // namespace vm
