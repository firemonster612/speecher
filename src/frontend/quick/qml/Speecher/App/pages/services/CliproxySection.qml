import QtQuick
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording
import Speecher.App

// CLI Proxy API's shared row on Models, and under a sign-in card in a Fix
// sheet: the directory its account files are in.
Section {
    title: Schema.row("cliproxyOauthDir").section
    caption: Schema.row("cliproxyOauthDir").sectionHelp
    SchemaRow { rowId: "cliproxyOauthDir" }
}
