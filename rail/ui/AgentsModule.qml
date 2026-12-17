import QtQuick
import Quickshell
import Quickshell.Io

// AGENTS // LIVE — active and recent chats across Devin, Codex, OpenCode,
// Claude Code, Pi and Hermes. The compiled `agents` helper (from agents-rs/)
// watches their session stores and live processes and emits one JSON line per
// tick.
RailModule {
  id: root
  label: "AGENTS // LIVE"
  readonly property int liveCount: agents.reduce(function(total, a) {
    return total + (a.active ? 1 : 0)
  }, 0)
  state: agents.length === 0 ? "IDLE"
    : liveCount > 0 && liveCount < agents.length ? liveCount + " LIVE · " + agents.length + " CHATS"
    : liveCount > 0 ? liveCount + " ACTIVE"
    : agents.length + " CHATS"
  stateDot: liveCount > 0 ? pal.ok : pal.mutedData

  property var agents: []
  property real maxHeight: Infinity
  height: Math.min(implicitHeight, maxHeight)
  clip: true

  readonly property var summaryFont: FontMetrics {
    font.family: "OCRA"
    font.pixelSize: 9
  }
  readonly property int cardSpacing: agents.length > 8 ? 3 : 10
  readonly property int cardBaseHeight: 24
  readonly property int lineSlots: {
    if (maxHeight === Infinity) return 6 * Math.max(1, liveCount)
    const reserved = 32 + Math.max(0, agents.length - 1) * cardSpacing
      + agents.length * cardBaseHeight
    return Math.max(0, Math.floor((maxHeight - reserved) / (summaryFont.height + 2)))
  }

  function lineAllowance(agent, idx) {
    if (maxHeight === Infinity) return 6
    if (liveCount > 0 && !agent.active) return 0
    let rank = 0
    if (liveCount > 0) {
      for (let i = 0; i < idx; i++) if (agents[i].active) rank++
    } else {
      rank = idx
    }
    const eligible = liveCount > 0 ? liveCount : agents.length
    const base = Math.floor(lineSlots / Math.max(1, eligible))
    const extra = lineSlots % Math.max(1, eligible)
    return Math.min(6, base + (rank < extra ? 1 : 0))
  }

  Column {
    width: parent.width
    spacing: root.cardSpacing

    Process {
      running: root.visible
      command: [
        Qt.resolvedUrl("agents").toString().replace("file://", "")]
      stdout: SplitParser {
        onRead: function(line) {
          try {
            root.agents = JSON.parse(line).agents || []
          } catch (e) {}
        }
      }
    }

    Repeater {
      model: root.agents

      Column {
        id: agentEntry
        required property var modelData
        readonly property int maxLines: root.lineAllowance(modelData, index)
        opacity: modelData.active ? 1.0 : 0.72
        width: parent ? parent.width : 300
        height: implicitHeight
        clip: true
        spacing: 2

        Text {
          id: agentHeading
          readonly property string kindLabel: modelData.kind === "codex" ? "CODEX"
            : modelData.kind === "opencode" ? "OPENCODE"
            : modelData.kind === "claude" ? "CLAUDE"
            : modelData.kind === "pi" ? "PI"
            : modelData.kind === "hermes" ? "HERMES"
            : "DEVIN"
          text: kindLabel + " — "
                + modelData.id.toUpperCase().replace(/-/g, "·")
          color: pal.accent
          font.family: "Blender Trial"
          font.pixelSize: 9
          font.letterSpacing: 1.3
        }

        Text {
          id: agentPrompt
          visible: modelData.prompt !== ""
          width: parent.width
          text: "> " + modelData.prompt
          color: pal.readout
          font.family: "OCRA"
          font.pixelSize: 9
          elide: Text.ElideRight
          maximumLineCount: 1
        }

        Repeater {
          model: agentEntry.modelData.lines.slice(0, agentEntry.maxLines)
          Text {
            required property string modelData
            width: parent.width
            text: modelData
            color: pal.mutedData
            font.family: "OCRA"
            font.pixelSize: 9
            elide: Text.ElideRight
            maximumLineCount: 1
          }
        }
      }
    }

    Text {
      visible: root.agents.length === 0
      text: "NO AGENTS RUNNING"
      color: pal.mutedData
      font.family: "Blender Trial"
      font.pixelSize: 9
      font.letterSpacing: 1.3
    }
  }
}
