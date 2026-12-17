import QtQuick
import Quickshell
import Quickshell.Wayland
import "ui"

// Oblivion Signal telemetry rail — a standalone Quickshell instance that draws
// the theme's peripheral instruments in the right-hand workspace gap.
// Launch with: quickshell -p <path-to-rail>
ShellRoot {
  id: shell

  // Shared instances injected into every module — one FileView on
  // colors.toml, one poll.sh process feeding all readouts.
  property var pal: Palette {}
  property var vitals: Vitals {}

  Variants {
    model: Quickshell.screens

    PanelWindow {
      required property var modelData
      screen: modelData

      anchors {
        top: true
        right: true
        bottom: true
      }
      margins {
        top: 40
        right: 18
        bottom: 16
      }
      implicitWidth: 356
      color: Qt.alpha(pal.bg, 0.88)
      exclusionMode: ExclusionMode.Ignore

      WlrLayershell.namespace: "oblivion-rail"
      WlrLayershell.layer: WlrLayer.Top
      WlrLayershell.keyboardFocus: WlrKeyboardFocus.None

      // Read-only instrumentation: clicks fall through to whatever is beneath
      // the rail, except for the Spotify transport row. The mask is applied
      // once when the window is created, so give it literal bounds matching
      // SignalModule's controls row (window-local 14,47 328x22).
      mask: Region {
        x: 14
        y: 47
        width: 328
        height: 22
      }

      Column {
        anchors {
          left: parent.left
          right: parent.right
          top: parent.top
          leftMargin: 14
          rightMargin: 14
          topMargin: 14
        }
        spacing: 24

        SignalModule {
          pal: shell.pal
          vitals: shell.vitals
        }
        VitalsModule {
          pal: shell.pal
          vitals: shell.vitals
        }
        TraceModule {
          pal: shell.pal
          vitals: shell.vitals
        }
        ScienceModule {
          pal: shell.pal
          vitals: shell.vitals
        }
        AgentsModule {
          pal: shell.pal
          vitals: shell.vitals
          // Process cards take priority over the agents' transcript tails.
          maxHeight: Math.max(0, procsModule.y - parent.y - y - parent.spacing)
        }
      }

      ProcsModule {
        id: procsModule
        anchors {
          left: parent.left
          right: parent.right
          bottom: parent.bottom
          leftMargin: 14
          rightMargin: 14
          bottomMargin: 14
        }
        pal: shell.pal
        vitals: shell.vitals
      }
    }
  }
}
