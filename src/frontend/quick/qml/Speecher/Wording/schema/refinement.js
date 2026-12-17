.pragma library

var chatCompletionsEfforts = [
    { id: "none", label: "None" }, { id: "low", label: "Low" },
    { id: "medium", label: "Medium" }, { id: "high", label: "High" }
]

// The refinement services, in order, are custom: their choices come from
// Models, and their sign-ins, runner and server live in its panels.
var rows = [
    { id: "refinementEnabled", page: "writing", section: "Cleanup level", kind: "toggle",
      label: "Clean up my words", help: "A service tidies what you said before it's pasted. Off, your words are pasted as spoken.",
      // What a Writing Profile says over its cleanup while this is off.
      offNote: "Refinement is off.",
      keywords: "refinement cleanup enable disable off none raw as spoken" },
    { id: "cleanupLevel", page: "writing", section: "Cleanup level", kind: "choice",
      label: "Cleanup level", help: "How much Speecher may change your words. A writing profile can set its own.",
      options: [
          { id: "light_cleanup", label: "Light" },
          { id: "balanced", label: "Medium" },
          { id: "strong_polish", label: "High" }
      ],
      keywords: "level strength light medium high polish" },
    { id: "refinementServices", page: "models", view: "refinement", section: "Services, in order", kind: "custom",
      label: "Services, in order",
      help: "Speecher uses the first one that works. If none does, your words are pasted as spoken. Each service's model is chosen here; a writing profile can pick its own.",
      addLabel: "Add a service", addHelp: "Used when the ones above are unavailable.",
      // Setup's first run, which folds each service's own choices away.
      briefHelp: "Speecher uses the first one that works. If none does, your words are pasted as spoken.",
      showChoices: "Each service's model, thinking and speed",
      // Every service of the job is in the order: none left to add.
      allAddedText: "Every service is in the list. Removing one keeps its sign-in and its choices here.",
      // Each entry's model, thinking and speed where supported.
      modelLabel: "Model", effortLabel: "Thinking", speedLabel: "Speed",
      effortOptions: {
          local: chatCompletionsEfforts,
          endpoint: chatCompletionsEfforts,
          openai: chatCompletionsEfforts.concat([{ id: "xhigh", label: "Extra high" }]),
          anthropic: [ { id: "low", label: "Low" }, { id: "medium", label: "Medium" }, { id: "high", label: "High" },
                       { id: "xhigh", label: "Extra high" }, { id: "max", label: "Max" } ]
      },
      speedOptions: {
          openai: [ { id: "standard", label: "Standard" }, { id: "fast", label: "Fast" }, { id: "ultrafast", label: "Ultrafast" } ],
          anthropic: [ { id: "standard", label: "Standard" }, { id: "fast", label: "Fast" } ]
      },
      speedFromSpeech: "When GPT-6.3 Astra does both jobs in one request, it runs at the speech model's speed.",
      apiSpeed: "An OpenAI API key cleans up at Standard speed, billed at the API's regular rate. Your speed choice applies again with a ChatGPT sign-in.",
      ultrafastPlans: "Ultrafast only works on ChatGPT Pro $500 and eligible Enterprise and Edu plans. Other plans run it at Standard.",
      ultrafastModels: "Ultrafast needs GPT-6 Astra or GPT-6.1 Sol. This model refines at Fast.",
      keywords: "provider service llm ai openai anthropic claude chatgpt local runner server model thinking effort reasoning speed fast ultrafast fallback backup order cleanup model server model runner model ollama qwen" },

    { id: "targetContextControl", page: "writing", section: "What cleanup sees", kind: "toggle",
      label: "Text around your cursor", help: "Lets cleanup fit what you are writing.",
      disabledHelp: "Turn on desktop accessibility to send the app's text.", usableWhen: "accessibility",
      keywords: "context surrounding text accessibility" },
    { id: "includeScreenshotContext", page: "writing", section: "What cleanup sees", kind: "toggle",
      label: "A screenshot", help: "Kept only for the current dictation. Only ChatGPT and Claude can read it.",
      disabledHelp: "Only ChatGPT and Claude refinement can use screenshots.", usableWhen: "screenshotReader",
      keywords: "screen capture image context vision screen recording permission" },
    // macOS's grant for screenshots, a System check while they are on.
    { id: "screenRecording", page: "writing", section: "What cleanup sees", kind: "custom",
      label: "Screen Recording", opens: "includeScreenshotContext" },

    { id: "customSystemPromptEnabled", page: "writing", section: "Custom system prompt", kind: "toggle",
      label: "Use a custom system prompt",
      help: "Replaces the built-in rules. Each profile's tone and your rules still apply.",
      keywords: "prompt rules override instructions advanced" },
    { id: "customSystemPrompt", page: "writing", section: "Custom system prompt", kind: "custom",
      label: "Prompt", help: "Selection editing and local models keep their own prompts.",
      keywords: "prompt edit text", enabledWhen: { id: "customSystemPromptEnabled", equals: true },
      disabledHelp: "Turn on a custom system prompt above to edit it." },
    { id: "resetCustomSystemPrompt", page: "writing", section: "Custom system prompt", kind: "custom",
      label: "Built-in prompt", help: "The built-in prompt, at Medium cleanup with no tone.", actionLabel: "Reset to built-in",
      keywords: "reset restore default prompt", enabledWhen: { id: "customSystemPromptEnabled", equals: true },
      disabledHelp: "The built-in prompt is in use." }
];
