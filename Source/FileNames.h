#pragma once
#include <juce_core/juce_core.h>

namespace ds
{
// The file a save dialog returned, with the extension appended only when it is missing. A name with dots
// ("Kick v1.2") keeps them; withFileExtension() would cut everything after the last dot.
inline juce::File withExtensionIfMissing (const juce::File& file, const juce::String& extension)
{
    const auto ext = extension.startsWithChar ('.') ? extension : "." + extension;
    if (file == juce::File() || file.hasFileExtension (ext))
        return file;
    return file.getSiblingFile (file.getFileName() + ext);
}

// True when the final name is not the one the dialog asked about and that file exists: the dialog's overwrite
// question did not cover it, so ask again before replacing it.
inline bool needsOverwriteQuestion (const juce::File& checkedByDialog, const juce::File& finalFile)
{
    return finalFile != checkedByDialog && finalFile.exists();
}
} // namespace ds
