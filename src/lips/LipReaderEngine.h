#pragma once

#include "providers/LocalSpeechEngine.h"

namespace speecher {

// The Local Model that reads lips, behind the same calls as the ones that
// listen: its audio is the LipCrops frames of a Silent Dictation. It cuts them
// into phrases where the mouth rests, and commits a phrase's words once it has
// seen all of it.
std::unique_ptr<LocalSpeechEngine> createLipReaderEngine();

class LipNetwork;
// One dictation's session on network, which it doesn't own.
std::unique_ptr<LocalSpeechEngine::Session> openLipSession(LipNetwork &network, std::function<bool()> shouldAbort);

} // namespace speecher
