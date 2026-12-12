#include "AudioFileIO.h"
#include <algorithm>

namespace vm
{
juce::String importFileWildcard()
{
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    return formats.getWildcardForAllFormats();
}

std::shared_ptr<AudioData> loadAudioFile (const juce::File& file, juce::String& error, const ProgressFn& progress)
{
    if (! file.existsAsFile())
    {
        error = "File not found: " + file.getFullPathName();
        return nullptr;
    }
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
    if (reader == nullptr)
    {
        error = "Not a readable audio file: " + file.getFileName();
        return nullptr;
    }
    if (reader->lengthInSamples <= 0 || reader->numChannels == 0 || ! (reader->sampleRate > 0.0))
    {
        error = "Empty audio file: " + file.getFileName();
        return nullptr;
    }

    auto audio = std::make_shared<AudioData>();
    audio->sampleRate = reader->sampleRate;
    const auto frames = (std::size_t) reader->lengthInSamples;
    const int channels = int (reader->numChannels);
    audio->channels.assign (std::size_t (channels), std::vector<float> (frames, 0.0f));

    constexpr int chunk = 1 << 16;
    std::vector<float*> dest (static_cast<std::size_t> (channels));
    for (std::size_t pos = 0; pos < frames;)
    {
        const int n = int (std::min<std::size_t> (std::size_t (chunk), frames - pos));
        for (int c = 0; c < channels; ++c) dest[std::size_t (c)] = audio->channels[std::size_t (c)].data() + pos;
        if (! reader->read (dest.data(), channels, juce::int64 (pos), n))
        {
            error = "Error while reading " + file.getFileName();
            return nullptr;
        }
        pos += std::size_t (n);
        if (progress && ! progress (float (double (pos) / double (frames))))
        {
            error = "Cancelled";
            return nullptr;
        }
    }
    return audio;
}

AudioFileFormat audioFileFormatForExtension (const juce::String& name)
{
    const auto ext = name.fromLastOccurrenceOf (".", false, false).toLowerCase();
    if (ext == "aif" || ext == "aiff") return AudioFileFormat::Aiff;
    if (ext == "flac") return AudioFileFormat::Flac;
    return AudioFileFormat::Wav;
}

juce::String extensionFor (AudioFileFormat f)
{
    return f == AudioFileFormat::Aiff ? ".aiff" : f == AudioFileFormat::Flac ? ".flac" : ".wav";
}

std::unique_ptr<juce::AudioFormatWriter> createAudioFileWriter (const juce::File& file, AudioFileFormat format, double sampleRate,
                                                                int numChannels, int bitDepth, juce::String& error)
{
    std::unique_ptr<juce::AudioFormat> audioFormat;
    if (format == AudioFileFormat::Aiff) audioFormat = std::make_unique<juce::AiffAudioFormat>();
    else if (format == AudioFileFormat::Flac) audioFormat = std::make_unique<juce::FlacAudioFormat>();
    else audioFormat = std::make_unique<juce::WavAudioFormat>();

    int bits = bitDepth <= 16 ? 16 : bitDepth <= 24 ? 24 : 32;
    if (format != AudioFileFormat::Wav) bits = std::min (bits, 24);

    file.getParentDirectory().createDirectory();
    file.deleteFile();
    std::unique_ptr<juce::OutputStream> stream = file.createOutputStream();
    if (stream == nullptr)
    {
        error = "Cannot write to " + file.getFullPathName();
        return nullptr;
    }
    auto options = juce::AudioFormatWriterOptions()
                       .withSampleRate (sampleRate)
                       .withNumChannels (numChannels)
                       .withBitsPerSample (bits)
                       .withSampleFormat (bits == 32 ? juce::AudioFormatWriterOptions::SampleFormat::floatingPoint
                                                     : juce::AudioFormatWriterOptions::SampleFormat::integral);
    auto writer = audioFormat->createWriterFor (stream, options);
    if (writer == nullptr)
    {
        stream.reset();
        file.deleteFile();
        error = "Unsupported format: " + juce::String (sampleRate, 0) + " Hz, " + juce::String (bits) + " bit, "
                + juce::String (numChannels) + " channel(s) as " + audioFormat->getFormatName();
    }
    return writer;
}

juce::Result writeAudioFile (const juce::File& file, const AudioData& audio, AudioFileFormat format, int bitDepth)
{
    juce::String error;
    auto writer = createAudioFileWriter (file, format, audio.sampleRate, int (audio.numChannels()), bitDepth, error);
    if (writer == nullptr) return juce::Result::fail (error);
    std::vector<const float*> src;
    for (const auto& c : audio.channels) src.push_back (c.data());
    constexpr std::size_t chunk = 1 << 16;
    for (std::size_t pos = 0; pos < audio.numFrames(); pos += chunk)
    {
        std::vector<const float*> at;
        for (auto* p : src) at.push_back (p + pos);
        const int n = int (std::min (chunk, audio.numFrames() - pos));
        if (! writer->writeFromFloatArrays (at.data(), int (at.size()), n)) return juce::Result::fail ("Write error: " + file.getFullPathName());
    }
    writer.reset();
    return juce::Result::ok();
}
} // namespace vm
