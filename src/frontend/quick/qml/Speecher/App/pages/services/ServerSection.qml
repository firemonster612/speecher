import QtQuick
import Speecher.Theme
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording
import Speecher.App

// One of Your servers on Services, and in a Fix sheet: the speech server or
// the refinement server, each a URL the person runs or rents for that job.
// Its rows: the URL, the speech server's path or the refinement server's
// format, the key, and the connection check, whose models that job's order
// suggests. Each row saves as it changes.
Section {
    id: section

    // "speech" or "refinement".
    required property string role
    readonly property bool speech: role === "speech"

    title: Schema.row(role + "EndpointUrl").section

    SchemaRow { rowId: section.role + "EndpointUrl" }
    SchemaRow { rowId: section.speech ? "speechEndpointPath" : "refinementEndpointFormat" }
    SchemaRow { rowId: section.role + "EndpointApiKey" }
    // The last verdict shows beside the button.
    // The row is stacked, so a long verdict, such as an error, wraps there
    // with the row's width to itself, under the title and help.
    SchemaRow {
        id: endpointTest
        readonly property var check: ModelText.endpointCheck(section.speech ? Models.speechEndpoint : Models.refinementEndpoint)
        rowId: section.role + "EndpointTest"
        stacked: true
        Row {
            width: parent.width
            spacing: Theme.space3
            Button {
                id: testButton
                objectName: section.role + "EndpointTestButton"
                text: endpointTest.spec.actionLabel
                iconName: endpointTest.spec.actionIcon
                size: "small"
                enabled: !endpointTest.check.busy
                anchors.verticalCenter: parent.verticalCenter
                onClicked: section.speech ? Models.testSpeechEndpoint() : Models.testRefinementEndpoint()
            }
            StatusText {
                objectName: section.role + "EndpointStatus"
                maximumWidth: parent.width - testButton.width - parent.spacing
                text: endpointTest.check.text
                busy: endpointTest.check.busy
                tone: endpointTest.check.tone
                indicator: endpointTest.check.dot ? "dot" : "none"
                anchors.verticalCenter: parent.verticalCenter
            }
        }
    }
}
