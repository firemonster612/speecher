.pragma library

// How a sign-in, health or provider state reads on the app pages, as a
// StatusText tone. States come from Accounts.services, System.checks and the
// providers in Models. Ready states are positive, which StatusText shows
// as plain text. Something to set up, sign in to or turn on is a warning;
// negative is for what failed or can't be used.

var tones = {
    signedIn: "positive", ok: "positive", ready: "positive",
    expired: "warning", attention: "warning", signedOut: "warning",
    offline: "warning", noModel: "warning", notDownloaded: "warning", noRunner: "warning", noServer: "warning", noKey: "warning", language: "warning",
    unknown: "warning", notChecked: "tertiary", missing: "warning", off: "warning",
    checkFailed: "negative", disabled: "negative", unusable: "negative"
};

function tone(state) { return tones[state] || "neutral"; }
function busy(state) { return state === "checking" || state === "working"; }
