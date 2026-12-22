#pragma once

#include <QList>

namespace speecher {

// How loud speech is at least, as RMS, in audio with these levels: well over
// its background, so a quiet microphone is heard too. Never over
// thresholdPercent of full scale, see isVoiced.
float speechLevel(QList<float> levels, int thresholdPercent);

// Whether a microphone that loud hears its owner, rather than what is left of
// the call's echo, while the call is callLevel loud.
bool overEcho(float level, float callLevel);

} // namespace speecher
