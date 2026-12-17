import QtQuick
import Quickshell
import qs.Commons

// The native lock field stays centered above this non-interactive layer.
// Luna is 5120 x 1440. Match the stock wallpaper's centered aspect crop.
Item {
  id: dial
  readonly property real scaleFactor: Math.max(width / 5120, height / 1440)
  readonly property real diameter: 874 * scaleFactor
  readonly property bool failed: parent && parent.failed
  readonly property bool checking: parent && parent.checking
  readonly property color ink: failed ? "#F48D77" : checking ? "#E2EFF8" : "#A3CFE3"

  SystemClock { id: clock; precision: SystemClock.Minutes }

  Canvas {
    anchors.centerIn: parent
    width: dial.diameter
    height: width
    onPaint: {
      const ctx = getContext("2d")
      const r = width / 2
      const shade = ctx.createRadialGradient(r, r, 0, r, r, r)
      shade.addColorStop(0, "#EC050C14")
      shade.addColorStop(0.48, "#B8050C14")
      shade.addColorStop(0.86, "#22050C14")
      shade.addColorStop(1, "#00050C14")
      ctx.clearRect(0, 0, width, height)
      ctx.fillStyle = shade
      ctx.fillRect(0, 0, width, height)
    }
  }

  // A pair of opposed sectors tracks the local minute. During verification
  // the sectors sweep the dial, and a failed attempt lights the whole ring.
  Item {
    id: orbit
    anchors.centerIn: parent
    width: dial.diameter
    height: width
    rotation: clock.date.getMinutes() * 6
    transform: Rotation {
      property real sweep: 0
      angle: dial.checking ? sweep : 0
      origin.x: orbit.width / 2
      origin.y: orbit.height / 2
      NumberAnimation on sweep {
        from: 0
        to: 360
        duration: 1800
        loops: Animation.Infinite
        running: dial.checking && !Style.reduceMotion
      }
    }
    Repeater {
      model: 120
      Item {
        required property int index
        anchors.fill: parent
        rotation: index * 3
        Rectangle {
          anchors.horizontalCenter: parent.horizontalCenter
          width: index % 5 === 0 ? 2 : 1
          height: Math.max(3, (index % 5 === 0 ? 15 : 8) * dial.scaleFactor)
          color: dial.ink
          opacity: dial.failed || index % 60 < 8 ? 1 : 0.25
        }
      }
    }
  }

  Text {
    id: time
    anchors.horizontalCenter: parent.horizontalCenter
    anchors.bottom: parent.verticalCenter
    anchors.bottomMargin: Math.max(48, 65 * dial.scaleFactor)
    text: Qt.formatTime(clock.date, "HH:mm")
    font.family: "OCRA"
    font.pixelSize: Math.min(120, Math.max(42, 110 * dial.scaleFactor))
    color: "#E2EFF8"
    style: Text.Raised
    styleColor: "#080D13"
  }

  Text {
    anchors.horizontalCenter: parent.horizontalCenter
    anchors.bottom: time.top
    anchors.bottomMargin: 6
    text: Qt.formatDate(clock.date, "ddd   dd MMM   yyyy").toUpperCase()
    font.family: "Saira"
    font.weight: Font.DemiBold
    font.pixelSize: Math.max(12, Math.round(18 * dial.scaleFactor))
    font.letterSpacing: 3
    color: "#B5D2E3"
  }

  Row {
    anchors.horizontalCenter: parent.horizontalCenter
    anchors.top: parent.verticalCenter
    anchors.topMargin: Math.max(94, 125 * dial.scaleFactor)
    spacing: 16
    Rectangle { width: 42; height: 1; color: dial.ink; anchors.verticalCenter: parent.verticalCenter }
    Text {
      text: dial.failed ? "RETRY" : dial.checking ? "VERIFYING" : "LOCKED"
      font.family: "Saira"
      font.weight: Font.DemiBold
      font.letterSpacing: 4
      font.pixelSize: Math.max(12, Math.round(16 * dial.scaleFactor))
      color: dial.ink
    }
    Rectangle { width: 42; height: 1; color: dial.ink; anchors.verticalCenter: parent.verticalCenter }
  }
}
