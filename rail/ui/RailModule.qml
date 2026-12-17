import QtQuick

// Shared frame for rail modules: an uppercase label left, a state readout
// right, a structural hairline underneath, then the module content.
Item {
  id: root

  default property alias content: contentColumn.children
  // Injected from shell.qml — shared instances, one FileView and one poller.
  property var pal: null
  property var vitals: null
  property string label: ""
  property string state: ""
  property bool alert: false
  property color stateDot: "transparent"
  property Component headerPrefix: null

  implicitWidth: parent ? parent.width : 300
  implicitHeight: layout.implicitHeight

  Column {
    id: layout
    anchors {
      left: parent.left
      right: parent.right
    }
    spacing: 8

    Item {
      width: parent.width
      height: Math.max(headerRow.implicitHeight, statusText.implicitHeight) + 7

      Row {
        id: headerRow
        spacing: 6

        Loader {
          sourceComponent: root.headerPrefix
          anchors.verticalCenter: parent.verticalCenter
        }

        Text {
          text: root.label
          color: pal.bright
          font.family: "Saira"
          font.weight: Font.DemiBold
          font.pixelSize: 11
          font.letterSpacing: 1.4
          font.capitalization: Font.AllUppercase
          anchors.verticalCenter: parent.verticalCenter
        }
      }

      Text {
        id: statusText
        anchors.right: parent.right
        anchors.verticalCenter: headerRow.verticalCenter
        width: Math.min(implicitWidth, Math.max(0, parent.width - headerRow.width - 22))
        text: root.state
        textFormat: Text.PlainText
        elide: Text.ElideRight
        color: root.alert ? pal.coralBright : pal.readout
        font.family: "OCRA"
        font.pixelSize: 10
      }

      Rectangle {
        anchors.right: statusText.left
        anchors.rightMargin: 6
        anchors.verticalCenter: statusText.verticalCenter
        width: 5
        height: 5
        color: root.stateDot
      }

      Rectangle {
        anchors {
          left: parent.left
          right: parent.right
          bottom: parent.bottom
        }
        height: 1
        color: Qt.alpha(pal.structural, 0.60)
      }
    }

    Column {
      id: contentColumn
      width: parent.width
      spacing: 4
    }
  }
}
