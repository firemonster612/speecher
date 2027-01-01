.pragma library

// Rows for Models' service panels: how Speecher signs in to ChatGPT, Gemini and
// Claude, what This computer runs, and Your servers. Models' orders put
// these services in order and choose each one's model; the sign-in, the
// runner and the servers live in the panels, once. Local CLI Proxy API
// accounts are chosen in their service's card.
var rows = [
    { id: "chatGptSignIn", page: "models", panel: "chatgpt", section: "ChatGPT", kind: "choice", control: "select",
      label: "Sign in with",
      plan: "ChatGPT plan",
      account: "Account",
      unavailable: "ChatGPT sign-in is unavailable in this build.",
      continueWith: "Continue with ChatGPT",
      signOut: "Sign out",
      signingOut: "Signing out…",
      waiting: "Continue in your browser.",
      keywords: "chatgpt openai codex cli login sign in source streaming dictation cli proxy",
      options: [
          { id: "speecher", label: "Your browser" },
          { id: "cli", label: "Codex CLI" },
          { id: "cliproxy", label: "CLI Proxy API" }
      ] },
    { id: "openAiCliproxyAccount", page: "models", panel: "chatgpt", section: "ChatGPT", kind: "custom",
      label: "Account",
      hiddenWhen: { id: "chatGptSignIn", notEquals: "cliproxy" },
      keywords: "chatgpt codex cli proxy account" },

    { id: "geminiSignIn", page: "models", panel: "gemini-ai", section: "Gemini", kind: "choice", control: "select",
      label: "Sign in with",
      account: "Google account",
      continueWith: "Continue with Google",
      signOut: "Sign out",
      waiting: "Continue in your browser.",
      keywords: "google gemini antigravity agy login cli proxy browser",
      options: [
          { id: "speecher", label: "Your browser" },
          { id: "cli", label: "Antigravity CLI" },
          { id: "cliproxy", label: "CLI Proxy API" }
      ] },
    { id: "geminiCliproxyAccount", page: "models", panel: "gemini-ai", section: "Gemini", kind: "custom",
      label: "Account",
      hiddenWhen: { id: "geminiSignIn", notEquals: "cliproxy" },
      keywords: "gemini google antigravity cli proxy account" },
    { id: "claudeSignIn", page: "models", panel: "claude", section: "Claude", kind: "choice", control: "select",
      label: "Sign in with",
      account: "Claude account",
      continueWith: "Continue with Claude",
      signOut: "Sign out",
      waiting: "Continue in your browser.",
      keywords: "login sign in claude code anthropic source account cli proxy browser",
      options: [
          { id: "speecher", label: "Your browser" },
          { id: "cli", label: "Claude Code" },
          { id: "cliproxy", label: "CLI Proxy API" }
      ] },
    { id: "anthropicCliproxyAccount", page: "models", panel: "claude", section: "Claude", kind: "custom",
      label: "Account",
      hiddenWhen: { id: "claudeSignIn", notEquals: "cliproxy" },
      keywords: "claude cli proxy account" },

    // CLI Proxy API's own row, shared by the services that use it.
    { id: "cliproxyOauthDir", page: "models", panel: "cliproxy", section: "CLI Proxy API", kind: "text",
      sectionHelp: "Shared by services that use CLI Proxy API.",
      label: "Account directory", help: "Where CLI Proxy API keeps its saved account files.",
      placeholder: "Detected automatically",
      keywords: "cli proxy api oauth folder path files auth dir" },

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

    { id: "refinementEndpointUrl", page: "models", view: "refinement", panel: "servers", section: "Your server for cleanup", kind: "text",
      label: "Server URL", help: "The API base.", placeholder: "http://localhost:11434/v1",
      keywords: "your server custom endpoint url base address host cli proxy api cleanup" },
    { id: "refinementEndpointFormat", page: "models", view: "refinement", panel: "servers", section: "Your server for cleanup", kind: "choice", control: "select",
      label: "Format", help: "The API the server speaks.",
      keywords: "api compatible chat completions messages",
      options: [
          { id: "openai", label: "OpenAI-compatible", help: "Chat Completions" },
          { id: "anthropic", label: "Anthropic-compatible", help: "Messages" }
      ] },
    { id: "refinementEndpointApiKey", page: "models", view: "refinement", panel: "servers", section: "Your server for cleanup", kind: "secret",
      label: "API key", help: "Optional. Stored in the system keychain when there is one.",
      placeholder: "sk-…", keywords: "token secret key server" },
    { id: "refinementEndpointTest", page: "models", view: "refinement", panel: "servers", section: "Your server for cleanup", kind: "custom",
      label: "Connection", help: "Checks the server answers, and lists its models on Models.", actionLabel: "Test connection", actionIcon: "plug-zap",
      keywords: "test check verify server" }
];
