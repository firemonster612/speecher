# Named cloud speech services

Status: accepted, 2026-12-08.

## Context

Speech to text could reach one cloud service of the person's choosing only
through Your server: a URL, a path, a key and a model, spoken to in
OpenAI's style. Groq, Deepgram and the rest each needed their address and
path typed by hand, only one could be set at a time, and the services that
don't speak OpenAI's style couldn't be used at all. The owner asked for
cloud services offered by name, about fifteen, each with its own key,
usable side by side in the speech Service Order.

Three shapes were weighed:

- **One kind `cloud`, with a preset and a key per preset.** The Service
  Order holds unique service ids with one choice each, so two cloud
  services in one order would need a preset field in every entry, its
  codec, its merging and every lookup by id. Encoding the preset in the id
  makes it the next option.
- **Presets that fill in Your server.** The smallest change, UI only, but
  it gives one service at a time and one key, and none of the services with
  their own request shape.
- **One id per service, from one table.** Each service is a row of
  `CloudSpeechServices`: its id, name, models, languages, request shape,
  key page and check. Core answers `ProviderId::Cloud` for any row's id and
  asks the table for the rest.

## Decision

**One id per service, rows of one table.** Fifteen services, each a row:
`openai-api`, `groq`, `deepgram`, `assemblyai`, `elevenlabs`, `openrouter`,
`mistral`, `xai`, `gemini`, `azure-speech`, `cohere`, `azure-openai`,
`together`, `deepinfra`, `speechmatics`. Four request shapes cover them,
with what differs as data in the row, on one shared upload transcriber.
Each sits in the speech Service Order as any service does, with its model
in its entry.

**All keys in one secret.** `CloudSpeechKeys` holds a small JSON object of
keys by service id, so the secret store's states, its settings-file
fallback, the keyring migration and Remove Speecher cover every key as one
more row of the existing table. A key is saved and cleared one service at a
time, and QML never reads one back.

**Added, not listed.** A service is added once it has a key or is in the
speech order. Only added services appear among the speech services, in
setup and as groups on Models; the rest wait in Add a service. Its panel
holds the key, an address (required for Azure, optional elsewhere for a
regional host), Test connection, which proves the key without sending
audio wherever the service allows, and Remove service. The UI asks
`Models.cloudServices` about each, its company's mark included, so a new
row needs no QML beyond that mark in `brands.js`.

## What it does not do

- Cleanup. These services are speech only; cleanup's Your server stays as
  it was.
- Live text. Every one sends its text after you stop, as Your server does.
- More than one Your server. Your server is still one address for each job,
  for anything else that speaks OpenAI's style.

## Consequences

- A sixteenth service is a row in `CloudSpeechServices`, its tests, and
  its company's mark in `brands.js`.
- Every service is built from its documentation and tested against a fake
  server; none has been called for real.
- The Android client has them too, from its own copy of the table
  (`CloudSpeechServices.kt`), without GPT-6.3 Astra and with `https://`
  addresses only. A change to a row here needs the same change there.
