# Quick cleanup UX prototype (throwaway)

The question: how should an on-device, non-LLM cleanup model (Hex's Cleanup Tagger 3.1) appear in Speecher's UI?

Open `index.html` in a browser. `?variant=A|B|C`, `&tab=models|panel|writing|setup|popup`. The dark panel at the top right changes the state.

- A: another cleanup service (a group on Models > Cleanup, usable anywhere in the Service Order).
- B: a mode on Writing ("Clean up with: Quick cleanup / A language model").
- C: an automatic backup switch on the order card.

Verdict (2026-12-10): A, plus Quick cleanup as the last entry of the default cleanup order for new installs, which gives C's benefit without a separate switch. B duplicated the Service Order on Writing; C hid what ran from Writing.
