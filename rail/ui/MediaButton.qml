import QtQuick

// Small hard-edged transport button used by the Spotify controls in
// SignalModule. Brightens on hover; the rail mask keeps app-wide clicks
// falling through to whatever is beneath the panel.
Rectangle {
  id: button
  property var pal: null
  property string glyph: ""
  signal clicked()

  width: 28
  height: 22
  color: mouse.containsMouse
    ? Qt.alpha(pal.accent, 0.18) : Qt.alpha(pal.surface, 0.35)
  border.width: 1
  border.color: mouse.containsMouse
    ? pal.accent : Qt.alpha(pal.structural, 0.70)

  Text {
    anchors.centerIn: parent
    text: button.glyph
    color: mouse.containsMouse ? pal.brightest : pal.readout
    font.family: "OCRA"
    font.pixelSize: 11
  }

  MouseArea {
    id: mouse
    anchors.fill: parent
    hoverEnabled: true
    cursorShape: Qt.PointingHandCursor
    onClicked: button.clicked()
  }
}
