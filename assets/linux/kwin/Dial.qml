import QtQuick
import org.kde.kwin
import org.kde.plasma.workspace.dbus

Item {
    id: bridge
    readonly property string peer: "@SWITCHBLADE_BUS@"
    readonly property string plugin: "@SWITCHBLADE_PLUGIN@"
    readonly property string channel: "org.anomalyco.Switchblade.Dial"
    readonly property string objectPath: "/org/anomalyco/Switchblade/Dial"
    property string serial: ""
    property string targetSerial: ""
    property var targetWindow: null
    property int launcherPid: 0

    function reply(payload) {
        SessionBus.asyncCall({ service: peer, path: objectPath, iface: channel,
                               member: "Report", signature: "(s)", arguments: [payload] },
                             () => {}, () => {})
    }

    function bounds(rect) {
        return [rect.x, rect.y, rect.width, rect.height].map(Math.round)
    }

    // Only the press carries a window snapshot. Keep the UUID as text through QML.
    function windowFacts(win) {
        if (!win || !win.output || !win.internalId) return []
        const id = String(win.internalId).replace(/[{}-]/g, "").toLowerCase()
        const facts = [id, win.pid, win.fullScreen ? 1 : 0].concat(bounds(win.frameGeometry))
        const screens = Workspace.screens
        for (let i = 0; i < screens.length; ++i) {
            const screen = screens[i]
            const desktop = Workspace.currentDesktopForScreen(screen)
            const work = Workspace.clientArea(Workspace.MaximizeArea, screen, desktop)
            facts.push(...bounds(screen.geometry), ...bounds(work), screen === win.output ? 1 : 0)
        }
        return facts
    }

    function windowTarget() {
        const active = Workspace.activeWindow
        if (active && active.pid !== launcherPid) {
            return active.normalWindow && !active.minimized ? active : null
        }
        const windows = Workspace.stackingOrder
        for (let i = windows.length - 1; i >= 0; --i) {
            const candidate = windows[i]
            if (candidate && candidate.pid !== launcherPid && candidate.normalWindow &&
                !candidate.minimized &&
                (candidate.onAllDesktops || candidate.desktops.indexOf(Workspace.currentDesktop) >= 0) &&
                (!candidate.activities.length || candidate.activities.indexOf(Workspace.currentActivity) >= 0)) return candidate
        }
        return null
    }

    function sample(phase, token) {
        const p = Workspace.cursorPos
        const point = [phase, token, Math.round(p.x), Math.round(p.y)]
        if (phase !== "press") {
            reply(point.join("\t"))
            return
        }
        const output = Workspace.screenAt(p)
        if (!output) {
            reply(["cancel", token].join("\t"))
            return
        }
        const area = Workspace.clientArea(Workspace.MaximizeArea, output, Workspace.currentDesktopForScreen(output))
        targetWindow = windowTarget()
        targetSerial = token
        reply(point.concat(output.name, bounds(output.geometry), bounds(area), windowFacts(targetWindow)).join("\t"))
    }

    DBusServiceWatcher {
        busType: BusType.Session
        watchedService: bridge.peer
        onRegisteredChanged: {
            if (registered) return
            sampleTimer.stop()
            bridge.serial = ""
            SessionBus.asyncCall({ service: "org.kde.KWin", path: "/Scripting",
                                   iface: "org.kde.kwin.Scripting", member: "unloadScript",
                                   signature: "(s)", arguments: [bridge.plugin] }, () => {}, () => {})
        }
    }

    SignalWatcher {
        busType: BusType.Session
        service: bridge.peer
        path: bridge.objectPath
        iface: bridge.channel

        function dbusStart(request) {
            const [token, pid] = request.split("\t")
            bridge.launcherPid = Number(pid)
            bridge.serial = token
            bridge.sample("press", token)
        }

        function dbusFinish(token) {
            if (bridge.serial !== token) return
            sampleTimer.stop()
            bridge.sample("release", token)
            bridge.serial = ""
        }

        function dbusCancel() {
            sampleTimer.stop()
            bridge.serial = ""
        }

        function dbusFrame(request) {
            const fields = request.split("\t")
            const win = bridge.targetWindow
            const active = Workspace.activeWindow
            if (fields.length !== 6 || fields[0] !== bridge.targetSerial || !win ||
                !win.moveable || (active && active !== win && active.pid !== bridge.launcherPid)) {
                bridge.reply(["frame", fields[0], 0].join("\t"))
                return
            }
            bridge.targetSerial = ""
            bridge.targetWindow = null
            const [op, x, y, width, height] = fields.slice(1).map(Number)
            if (op === 0) {
                if (win.fullScreen) win.fullScreen = false
                if (win.maximizeMode !== 0) win.setMaximize(false, false)
                win.frameGeometry = Qt.rect(x, y, width, height)
            } else if (op === 1 || op === 2) {
                win.fullScreen = op === 2
            }
            bridge.reply(["frame", fields[0], 1].join("\t"))
        }
    }

    Connections {
        target: Workspace
        enabled: bridge.serial.length > 0
        function onCursorPosChanged() {
            if (!sampleTimer.running) sampleTimer.start()
        }
    }

    Timer {
        id: sampleTimer
        interval: 8
        onTriggered: {
            if (bridge.serial.length > 0) bridge.sample("move", bridge.serial)
        }
    }

    Component.onCompleted: reply("ready")
}
