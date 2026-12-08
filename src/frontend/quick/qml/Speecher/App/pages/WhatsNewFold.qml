pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording
import "app"

// About's fold: what changed in this build and in the releases the update
// crossed, then the settings added since the version run before. The
// Settings dialog opens on it after an update, and building it is seeing
// the news.
Page {
    id: page
    objectName: "whatsNewFold"
    subtitle: Schema.fold("whatsNew").summary

    // A nightly's commits and their comparison, then the releases' notes,
    // each one Section. Fixed for the run, so nothing comes or goes while
    // the fold is open.
    readonly property var _news: {
        const news = Updates.whatsNew
        const lines = (news.commits || []).map(page.t.commit)
        if (news.comparison) lines.push(page.t.compareCommits(news.comparison))
        const builds = lines.length ? [{ version: "", sections: [{ title: page.t.commits, items: lines }] }] : []
        return builds.concat(news.releases || [])
    }
    // Settings added since the version run before the update.
    readonly property var _newSettings: Object.keys(Schema.since).filter(id => Updates.newSince(Schema.since[id]))

    readonly property var t: ({
        release: v => v ? "Speecher " + v : "This build",
        commits: "Commits",
        // A line of Markdown: the title, then its pull request or commit as a link.
        commit: c => c.title + " ([" + (c.pullRequest ? "#" + c.pullRequest : c.sha) + "](" + c.url + "))",
        compareCommits: url => "[Compare commits](" + url + ")",
        allReleases: "All releases",
        newSettings: "New settings",
        newSettingsCaption: "Added since the version you used before."
    })

    Component.onCompleted: Updates.acknowledgeWhatsNew()

    headerActions: [ Button { text: page.t.allReleases; variant: "ghost"; size: "small"; trailingIcon: "external-link"; onClicked: Updates.openAllReleases() } ]

    Repeater {
        model: page._news
        Section {
            id: news
            required property var modelData
            title: page.t.release(modelData.version)
            ReleaseNotes { groups: news.modelData.sections }
        }
    }

    // Each a way to it.
    Reveal {
        open: page._newSettings.length > 0
        Section {
            title: page.t.newSettings
            caption: page.t.newSettingsCaption
            RowList {
                id: newSettings
                values: page._newSettings
                delegate: SettingRow {
                    required property string key
                    required property int index
                    readonly property var spec: Schema.row(key)
                    first: index === 0 && newSettings.first
                    title: spec.label
                    help: spec.help || ""
                    clickable: true
                    trailingText: Schema.page(spec.page).title
                    onClicked: Navigation.follow(spec.page, key)
                }
            }
        }
    }
}
