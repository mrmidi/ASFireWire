import SwiftUI

/// TC Electronic Konnekt controls laid out the way TC Near showed them: one tab
/// per page (Mixer, Setup, About), one card per section.
///
/// The driver names each Konnekt node "Page/Section" (TcKonnektControlModel.hpp,
/// BuildKonnektControls), so this view only groups; every control is the generic
/// ParameterRow and every write goes through the same view model.
struct KonnektPanelView: View {
    let snapshot: ControlSnapshot
    @ObservedObject var model: DeviceControlsViewModel

    @State private var page: String = ""
    @State private var showInactive = false

    static let family = "tc-konnekt"

    var body: some View {
        let pages = Self.pages(snapshot)
        VStack(alignment: .leading, spacing: 14) {
            HStack {
                Picker("Page", selection: Binding(get: { page.isEmpty ? (pages.first ?? "") : page },
                                                  set: { page = $0 })) {
                    ForEach(pages, id: \.self) { Text($0).tag($0) }
                }
                .pickerStyle(.segmented)
                .labelsHidden()
                .fixedSize()
                Spacer()
                Toggle("Show controls of other scenes", isOn: $showInactive)
                    .toggleStyle(.switch)
                    .controlSize(.small)
            }
            let current = page.isEmpty ? (pages.first ?? "") : page
            LazyVGrid(columns: [GridItem(.adaptive(minimum: 300), spacing: 14, alignment: .top)],
                      alignment: .leading, spacing: 14) {
                ForEach(Self.sections(snapshot, page: current)) { node in
                    section(node)
                }
            }
        }
    }

    @ViewBuilder private func section(_ node: ControlNode) -> some View {
        let parameters = snapshot.parameters(of: node.id).filter { showInactive || $0.applicable }
        VStack(alignment: .leading, spacing: 10) {
            Text(Self.sectionName(node))
                .font(.headline)
            if parameters.isEmpty {
                Text("Not used in the current scene.")
                    .font(.callout)
                    .foregroundStyle(.secondary)
            }
            ForEach(parameters) { parameter in
                ParameterRow(parameter: parameter, state: model.writeState(parameter.id)) { value in
                    Task { await model.write(parameter.id, value) }
                }
            }
        }
        .padding()
        .frame(maxWidth: .infinity, alignment: .leading)
        .background(.ultraThinMaterial, in: RoundedRectangle(cornerRadius: 12))
    }

    /// Pages in the order the driver lists their first section.
    static func pages(_ snapshot: ControlSnapshot) -> [String] {
        var seen: [String] = []
        for node in snapshot.nodes {
            let name = pageName(node)
            if !seen.contains(name) { seen.append(name) }
        }
        return seen
    }

    static func sections(_ snapshot: ControlSnapshot, page: String) -> [ControlNode] {
        snapshot.nodes.filter { pageName($0) == page && !snapshot.parameters(of: $0.id).isEmpty }
    }

    static func pageName(_ node: ControlNode) -> String {
        guard let slash = node.name.firstIndex(of: "/") else { return "Controls" }
        return String(node.name[..<slash])
    }

    static func sectionName(_ node: ControlNode) -> String {
        guard let slash = node.name.firstIndex(of: "/") else { return node.name }
        return String(node.name[node.name.index(after: slash)...])
    }
}
