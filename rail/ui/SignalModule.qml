import QtQuick
import Quickshell
import Quickshell.Io
import Quickshell.Services.Mpris

RailModule {
  id: root
  label: "SIGNAL // CH 03"
  state: live ? (peakBand ? "LIVE" : "SILENCE") : "SIMULATED"
  stateDot: live ? (peakBand ? pal.bright : pal.mutedData) : pal.caution

  readonly property int columns: 48
  property bool live: false
  property var levels: []
  property var peaks: []
  property var holdUntil: []
  property double lastFrame: 0
  property double nextReadout: 0
  property int peakBand: 0
  property int peakPercent: 0

  // Spotify's MPRIS player, while the app is running; null otherwise.
  readonly property var spotify: {
    if (!Mpris.players) return null
    var list = Mpris.players.values || []
    for (var i = 0; i < list.length; i++) {
      var p = list[i]
      var id = ((p.identity || "") + " " + (p.desktopEntry || "")
        + " " + (p.dbusName || "")).toLowerCase()
      if (id.indexOf("spotify") >= 0) return p
    }
    return null
  }
  // Keep the caps steady for a beat, then let them fall one scale per second.
  function frame(values, isLive) {
    const now = Date.now()
    const decay = Math.max(0, now - lastFrame) / 1000
    const reset = live !== isLive
    lastFrame = now
    live = isLive
    levels = values
    let strongest = -1
    for (let i = 0; i < columns; i++) {
      if (reset || values[i] >= (peaks[i] || 0)) {
        peaks[i] = values[i]
        holdUntil[i] = now + 300
      } else if (now > holdUntil[i]) {
        peaks[i] = Math.max(values[i], peaks[i] - decay)
      }
      if (peaks[i] > 0 && (strongest < 0 || peaks[i] > peaks[strongest])) strongest = i
    }
    if (reset || now >= nextReadout) {
      peakBand = strongest + 1
      peakPercent = strongest < 0 ? 0 : Math.round(peaks[strongest] * 100)
      nextReadout = now + 250
    }
    graph.requestPaint()
  }

  property bool spectrumWanted: true

  property Process spectrum: Process {
    running: root.visible && root.spectrumWanted
    command: ["cava", "-p", Qt.resolvedUrl("../cava.conf").toString().replace("file://", "")]
    stdout: SplitParser {
      onRead: function(line) {
        const parts = line.split(";")
        if (parts.length < root.columns) return
        const values = []
        for (let i = 0; i < root.columns; i++) {
          const value = Number(parts[i])
          if (!Number.isFinite(value)) return
          values.push(Math.max(0, Math.min(1, value / 1000)))
        }
        root.frame(values, true)
      }
    }
    // cava exits when PipeWire restarts or was not ready yet at session start;
    // QML never respawns an exited Process on its own, so retry it here.
    onExited: {
      root.live = false
      root.spectrumWanted = false
      root.spectrumRestart.start()
    }
  }

  property Timer spectrumRestart: Timer {
    interval: 2000
    onTriggered: root.spectrumWanted = true
  }

  // With no cava, keep the CPU-biased walk explicitly marked as simulated.
  property Timer simulation: Timer {
    interval: 220
    repeat: true
    running: root.visible && !root.live
    onTriggered: {
      const values = []
      for (let i = 0; i < root.columns; i++) {
        const target = 0.14 + vitals.cpu / 150 * (0.35 + (i * 7 % 13) / 20)
        const old = root.levels[i] || target
        values.push(Math.max(0.04, Math.min(1, old + (target - old) * 0.18 + (Math.random() - 0.5) * 0.24)))
      }
      root.frame(values, false)
    }
  }

  // Spotify transport — only present while Spotify is running.
  Item {
    id: spotifyControls
    visible: root.spotify !== null
    width: parent.width
    height: 22

    Text {
      anchors {
        left: parent.left
        verticalCenter: parent.verticalCenter
      }
      text: "SPOTIFY"
      color: pal.mutedData
      font.family: "Blender Trial"
      font.pixelSize: 9
      font.letterSpacing: 1.3
    }

    Row {
      anchors {
        right: parent.right
        verticalCenter: parent.verticalCenter
      }
      spacing: 4

      MediaButton {
        pal: root.pal
        glyph: "<<"
        onClicked: { if (root.spotify) root.spotify.previous() }
      }
      MediaButton {
        pal: root.pal
        glyph: root.spotify && root.spotify.isPlaying ? "||" : ">"
        onClicked: { if (root.spotify) root.spotify.togglePlaying() }
      }
      MediaButton {
        pal: root.pal
        glyph: ">>"
        onClicked: { if (root.spotify) root.spotify.next() }
      }
    }
  }

  Item {
    width: parent.width
    height: 12
    Text {
      text: root.live ? "FFT  /  48 BANDS" : "CPU  /  48 BANDS"
      font.family: "Saira"
      font.pixelSize: 9
      font.letterSpacing: 1.2
      color: pal.readout
    }
    Text {
      anchors.right: parent.right
      text: root.peakBand ? "PEAK  " + String(root.peakBand).padStart(2, "0") + "   " + root.peakPercent + "%" : "PEAK  --   0%"
      font.family: "OCRA"
      font.pixelSize: 10
      color: root.peakBand ? pal.coralBright : pal.mutedData
    }
  }

  Canvas {
    id: graph
    width: parent.width
    height: 64
    onPaint: {
      const ctx = getContext("2d")
      ctx.clearRect(0, 0, width, height)
      const base = 49
      const pitch = width / root.columns
      ctx.fillStyle = Qt.alpha(pal.structural, 0.36)
      for (let y = 1; y < base; y += 12) ctx.fillRect(0, y, width, 1)
      ctx.fillStyle = pal.structural
      ctx.fillRect(0, base, width, 1)
      for (let i = 0; i < root.columns; i++) {
        const x = Math.round((i + 0.5) * pitch - 2)
        const lit = Math.round((root.levels[i] || 0) * 16)
        const peak = root.peaks[i] || 0
        const selected = i + 1 === root.peakBand
        ctx.fillStyle = selected ? pal.coralBright : pal.accent
        for (let j = 0; j < lit; j++) ctx.fillRect(x, base - (j + 1) * 3, 4, 2)
        ctx.globalAlpha = 0.4
        for (let j = 0; j < Math.round(lit / 4); j++) ctx.fillRect(x, base + 2 + j * 3, 4, 2)
        ctx.globalAlpha = 1
        if (peak > 0) {
          ctx.fillStyle = selected ? pal.coralBright : pal.brightest
          ctx.fillRect(x, base - Math.ceil(peak * 48) - 1, 4, 1)
        }
      }
    }
  }

  Item {
    width: parent.width
    height: 14
    Repeater {
      model: [1, 12, 24, 36, 48]
      Text {
        required property int modelData
        x: Math.max(0, Math.min(parent.width - width, parent.width * (modelData - 0.5) / root.columns - width / 2))
        text: String(modelData).padStart(2, "0")
        font.family: "OCRA"
        font.pixelSize: 9
        color: pal.mutedData
      }
    }
  }
}
