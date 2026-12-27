.pragma library

// Rows for Models' service panels: how Speecher signs in to ChatGPT and
// Claude, what This computer runs, and Your servers. Models' orders put
// these services in order and choose each one's model; the sign-in, the
// runner and the servers live in the panels, once. Local CLI Proxy API
// accounts are chosen in their service's card.
var rows = [
    { id: "openAiAuthMode", page: "models", view: "refinement", panel: "chatgpt", section: "ChatGPT", kind: "choice", control: "select",
      label: "Text cleanup source",
      help: "OpenAI bills API keys separately from ChatGPT.",
      plan: "ChatGPT plan",
      account: "Account",
      shared: "One sign-in for speech and text cleanup on your plan.",
      speechOnly: "For speech. Text cleanup uses your chosen API key or proxy.",
      unavailable: "ChatGPT sign-in is unavailable in this build.",
      continueWith: "Continue with ChatGPT",
      signOut: "Sign out",
      signingOut: "Signing out…",
      waiting: "Continue in your browser.",
      billing: "Text cleanup billing",
      proxyNoUrl: "Without a server URL, cleanup uses your ChatGPT plan.",
      autoFound: "Using %1.",
      autoHelp: "Automatic uses a separately billed API key only if you haven't set up ChatGPT.",
      // A search for the API key lands here while another sign-in hides it.
      keyHint: "To enter an API key, choose API key saved in Speecher.",
      keywords: "chatgpt openai api key environment source billing proxy",
      options: [
          { id: "auto", label: "Automatic", help: "Uses your ChatGPT plan if set up, otherwise an OpenAI API key." },
          { id: "chatgpt", label: "ChatGPT plan" },
          { id: "codex_api_key", label: "API key from the Codex app" },
          { id: "env", label: "API key from the environment", help: "OPENAI_API_KEY" },
          { id: "settings", label: "API key saved in Speecher" },
          { id: "cliproxy", label: "CLI Proxy API server" }
      ] },
    { id: "openAiApiKey", page: "models", view: "refinement", panel: "chatgpt", section: "ChatGPT", kind: "secret",
      label: "OpenAI API key", help: "Stored in the system keychain when there is one.",
      placeholder: "sk-…", keywords: "openai key secret token" },
    { id: "chatGptSignIn", page: "models", panel: "chatgpt", section: "ChatGPT", kind: "choice", control: "select",
      label: "Sign in with", help: "Every ChatGPT model uses this sign-in.",
      keywords: "chatgpt codex cli login sign in source streaming dictation cli proxy",
      options: [{ id: "speecher", label: "Your browser", help: "Speecher keeps its own sign-in." },
                { id: "codex", label: "Codex CLI", help: "Uses the sign-in from codex login." },
                { id: "cliproxy", label: "CLI Proxy API", help: "Uses a local account file." }] },
    { id: "openAiCliproxyAccount", page: "models", panel: "chatgpt", section: "ChatGPT", kind: "custom",
      label: "Account", help: "The local CLI Proxy API account ChatGPT signs in with.",
      hiddenWhen: { id: "chatGptSignIn", notEquals: "cliproxy" },
      keywords: "chatgpt codex cli proxy account" },

    { id: "geminiAuthMode", page: "models", panel: "gemini-ai", section: "Gemini", kind: "choice", control: "select",
      label: "Sign in with", help: "Every Gemini model uses this sign-in.",
      keywords: "google gemini antigravity agy login cli proxy api key",
      options: [
          { id: "antigravity", label: "Antigravity CLI" },
          { id: "cliproxy", label: "CLI Proxy API" },
          { id: "apiKey", label: "Gemini API key" }
      ] },
    { id: "anthropicAuthMode", page: "models", panel: "claude", section: "Claude", kind: "choice", control: "select",
      label: "Sign in with",
      help: "For local cleanup, install Claude Code and use /login in the CLI. With CLI Proxy API, cleanup needs a server URL and key.",
      keywords: "login sign in claude code anthropic source account",
      options: [
          { id: "oauth", label: "Claude Code" },
          { id: "cliproxy", label: "CLI Proxy API" }
      ] },
    { id: "anthropicCliproxyAccount", page: "models", panel: "claude", section: "Claude", kind: "custom",
      label: "Account", help: "The local CLI Proxy API account to use for speech.",
      keywords: "claude cli proxy account" },

    // CLI Proxy API's own rows, shared by the services that use it.
    { id: "cliproxyOauthDir", page: "models", panel: "cliproxy", section: "CLI Proxy API", kind: "text",
      sectionHelp: "Shared by services that use CLI Proxy API.",
      label: "Account directory", help: "Where CLI Proxy API keeps its saved account files.",
      placeholder: "Detected automatically",
      keywords: "cli proxy api oauth folder path files auth dir" },
    { id: "cliproxyBaseUrl", page: "models", panel: "cliproxy", section: "CLI Proxy API", kind: "text",
      label: "Server URL", help: "Required for Gemini through CLI Proxy API. ChatGPT and Claude can also use local account files.",
      placeholder: "https://…",
      keywords: "cli proxy api endpoint host address base url remote" },
    { id: "cliproxyApiKey", page: "models", panel: "cliproxy", section: "CLI Proxy API", kind: "secret",
      label: "CLI Proxy API server key", help: "A key the server accepts. Needed when a server URL is set.",
      placeholder: "A key the server accepts",
      keywords: "cli proxy api secret token password" },

    // This computer: the Local Models speech can run, and the Local
    // Runner cleanup runs on. Which model each job runs is its
    // order's choice. speechLocalModel is the downloaded models in a Fix
    // sheet.
    { id: "speechLocalModel", page: "models", view: "speech", section: "Speech models", kind: "custom",
      label: "Speech to text",
      // %1 is the downloaded models' names.
      help: "Downloaded: %1. The order on Models picks the one to use.",
      emptyHelp: "No model is downloaded yet. Download one to dictate on this computer.",
      actionLabel: "Open Models", keywords: "local model whisper parakeet offline download this computer" },
    { id: "localRunner", page: "models", view: "refinement", panel: "computer", section: "Cleanup on this computer", kind: "custom",
      label: "Runner", help: "The app on this computer that runs cleanup models. The order on Models picks the model.",
      placeholder: "Not selected",
      keywords: "runner ollama lm studio llama-server llama.cpp offline local cleanup this computer" },
    { id: "localRunnerDetect", page: "models", view: "refinement", panel: "computer", section: "Cleanup on this computer", kind: "custom",
      label: "Runners on this computer", help: "Checks which runners are running on this computer.",
      keywords: "look for detect scan find runners again" },

    // Your servers: one for speech, one for refinement. Each one's model is
    // its entry's in that job's order.
    { id: "speechEndpointUrl", page: "models", view: "speech", panel: "servers", section: "Your server for speech to text", kind: "text",
      label: "Server URL", help: "Any server with an OpenAI-style audio transcriptions API, such as whisper.cpp.",
      placeholder: "http://localhost:8080", keywords: "your server custom endpoint url host whisper.cpp self-hosted speech" },
    { id: "speechEndpointPath", page: "models", view: "speech", panel: "servers", section: "Your server for speech to text", kind: "text",
      label: "Path", help: "whisper.cpp uses /inference.",
      keywords: "server path route inference" },
    { id: "speechEndpointApiKey", page: "models", view: "speech", panel: "servers", section: "Your server for speech to text", kind: "secret",
      label: "API key", help: "Optional. Stored in the system keychain when there is one.",
      placeholder: "Optional", keywords: "server token secret key bearer" },
    { id: "speechEndpointTest", page: "models", view: "speech", panel: "servers", section: "Your server for speech to text", kind: "custom",
      label: "Connection", help: "Lists the server's models on Models.", actionLabel: "Test connection", actionIcon: "plug-zap",
      keywords: "server test connection check reachable" },

    { id: "refinementEndpointUrl", page: "models", view: "refinement", panel: "servers", section: "Your server for refinement", kind: "text",
      label: "Server URL", help: "The API base.", placeholder: "http://localhost:11434/v1",
      // Fills in the CLI Proxy API server the sign-in names, which then
      // sends its key.
      cliproxyLabel: "Use the CLI Proxy API server", cliproxyHelp: "Fills in %1, which takes the CLI Proxy API server key.",
      keywords: "your server custom endpoint url base address host cli proxy api cleanup" },
    { id: "refinementEndpointFormat", page: "models", view: "refinement", panel: "servers", section: "Your server for refinement", kind: "choice", control: "select",
      label: "Format", help: "The API the server speaks.",
      keywords: "api compatible chat completions messages",
      options: [
          { id: "openai", label: "OpenAI-compatible", help: "Chat Completions" },
          { id: "anthropic", label: "Anthropic-compatible", help: "Messages" }
      ] },
    { id: "refinementEndpointApiKey", page: "models", view: "refinement", panel: "servers", section: "Your server for refinement", kind: "secret",
      label: "API key", help: "Optional. Stored in the system keychain when there is one.",
      placeholder: "sk-…", keywords: "token secret key server" },
    { id: "refinementEndpointTest", page: "models", view: "refinement", panel: "servers", section: "Your server for refinement", kind: "custom",
      label: "Connection", help: "Checks the server answers, and lists its models on Models.", actionLabel: "Test connection", actionIcon: "plug-zap",
      keywords: "test check verify server" }
];
