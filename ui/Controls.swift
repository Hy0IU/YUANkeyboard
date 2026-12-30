import AppKit

func ink(_ red: CGFloat, _ green: CGFloat, _ blue: CGFloat) -> NSColor {
    NSColor(srgbRed: red, green: green, blue: blue, alpha: 1)
}

let accent = ink(0.17, 0.68, 0.72)

func label(_ text: String, size: CGFloat = 13, weight: NSFont.Weight = .regular,
           color: NSColor = .labelColor) -> NSTextField {
    let field = NSTextField(labelWithString: text)
    field.font = .systemFont(ofSize: size, weight: weight)
    field.textColor = color
    field.setContentCompressionResistancePriority(.defaultHigh, for: .horizontal)
    return field
}

func icon(_ name: String, color: NSColor = .secondaryLabelColor, size: CGFloat = 17) -> NSImageView {
    let configuration = NSImage.SymbolConfiguration(pointSize: size, weight: .medium)
    let view = NSImageView()
    view.image = NSImage(systemSymbolName: name, accessibilityDescription: nil)?
        .withSymbolConfiguration(configuration)
    view.contentTintColor = color
    view.setContentCompressionResistancePriority(.required, for: .horizontal)
    return view
}

func stack(_ axis: NSUserInterfaceLayoutOrientation, _ spacing: CGFloat, _ views: [NSView]) -> NSStackView {
    let result = NSStackView(views: views)
    result.orientation = axis
    result.alignment = axis == .vertical ? .leading : .centerY
    result.spacing = spacing
    return result
}

func gap() -> NSView {
    let view = NSView()
    view.setContentHuggingPriority(.defaultLow, for: .horizontal)
    view.setContentHuggingPriority(.defaultLow, for: .vertical)
    return view
}

func pin(_ child: NSView, in parent: NSView, horizontal: CGFloat = 0, vertical: CGFloat = 0) {
    child.translatesAutoresizingMaskIntoConstraints = false
    parent.addSubview(child)
    NSLayoutConstraint.activate([
        child.leadingAnchor.constraint(equalTo: parent.leadingAnchor, constant: horizontal),
        child.trailingAnchor.constraint(equalTo: parent.trailingAnchor, constant: -horizontal),
        child.topAnchor.constraint(equalTo: parent.topAnchor, constant: vertical),
        child.bottomAnchor.constraint(equalTo: parent.bottomAnchor, constant: -vertical)
    ])
}

final class Surface: NSView {
    private let fill: NSColor
    private let stroke: NSColor?
    private let radius: CGFloat

    init(_ fill: NSColor, stroke: NSColor? = nil, radius: CGFloat = 10) {
        self.fill = fill
        self.stroke = stroke
        self.radius = radius
        super.init(frame: .zero)
    }

    required init?(coder: NSCoder) { nil }

    override func viewDidChangeEffectiveAppearance() {
        super.viewDidChangeEffectiveAppearance()
        needsDisplay = true
    }

    override func draw(_ dirtyRect: NSRect) {
        let path = NSBezierPath(roundedRect: bounds.insetBy(dx: 0.5, dy: 0.5),
                                xRadius: radius, yRadius: radius)
        fill.setFill()
        path.fill()
        if let stroke {
            stroke.setStroke()
            path.lineWidth = 1
            path.stroke()
        }
    }
}

func card(_ child: NSView, padding: CGFloat = 16) -> NSView {
    let view = Surface(.controlBackgroundColor, stroke: .separatorColor)
    pin(child, in: view, horizontal: padding, vertical: padding)
    return view
}

final class Button: NSButton {
    private let performAction: () -> Void

    init(_ title: String, action: @escaping () -> Void) {
        performAction = action
        super.init(frame: .zero)
        self.title = title
        font = .systemFont(ofSize: 13)
        bezelStyle = .rounded
        target = self
        self.action = #selector(activate)
        setContentHuggingPriority(.required, for: .horizontal)
        setContentCompressionResistancePriority(.required, for: .horizontal)
    }

    required init?(coder: NSCoder) { nil }
    @objc private func activate() { performAction() }
}

final class Choice: NSButton {
    private let performAction: () -> Void
    private let name: String
    private let symbol: String
    private let tone: NSColor
    private let centered: Bool
    var chosen = false { didSet { needsDisplay = true; setAccessibilityValue(chosen ? 1 : 0) } }

    init(_ name: String, symbol: String, tone: NSColor = accent, centered: Bool = false,
         action: @escaping () -> Void) {
        self.name = name
        self.symbol = symbol
        self.tone = tone
        self.centered = centered
        performAction = action
        super.init(frame: .zero)
        title = name
        isBordered = false
        target = self
        self.action = #selector(activate)
        setAccessibilityLabel(name)
        translatesAutoresizingMaskIntoConstraints = false
        heightAnchor.constraint(equalToConstant: 36).isActive = true
    }

    required init?(coder: NSCoder) { nil }
    @objc private func activate() { performAction() }

    override func viewDidChangeEffectiveAppearance() {
        super.viewDidChangeEffectiveAppearance()
        needsDisplay = true
    }

    override func highlight(_ flag: Bool) {
        super.highlight(flag)
        needsDisplay = true
    }

    override func draw(_ dirtyRect: NSRect) {
        let background = NSBezierPath(roundedRect: bounds.insetBy(dx: 0.5, dy: 0.5), xRadius: 8, yRadius: 8)
        if chosen || isHighlighted {
            tone.withAlphaComponent(isHighlighted ? 0.23 : 0.16).setFill()
            background.fill()
        }
        if chosen, centered {
            tone.withAlphaComponent(0.34).setStroke()
            background.stroke()
        }
        let attributes: [NSAttributedString.Key: Any] = [
            .font: NSFont.systemFont(ofSize: 13, weight: chosen ? .semibold : .medium),
            .foregroundColor: NSColor.labelColor
        ]
        let textSize = (name as NSString).size(withAttributes: attributes)
        let start = centered ? (bounds.width - (textSize.width + 23)) / 2 : 11
        let textOrigin = NSPoint(x: start + 23, y: (bounds.height - textSize.height) / 2)
        (name as NSString).draw(at: textOrigin, withAttributes: attributes)
        let configuration = NSImage.SymbolConfiguration(pointSize: 14, weight: .medium)
            .applying(NSImage.SymbolConfiguration(paletteColors: [chosen || centered ? tone : .secondaryLabelColor]))
        if let image = NSImage(systemSymbolName: symbol, accessibilityDescription: nil)?
            .withSymbolConfiguration(configuration) {
            image.draw(in: CGRect(x: start, y: (bounds.height - 16) / 2, width: 16, height: 16))
        }
    }
}

final class KeyboardArt: NSView {
    private let tone: NSColor

    init(tone: NSColor) {
        self.tone = tone
        super.init(frame: .zero)
        translatesAutoresizingMaskIntoConstraints = false
        NSLayoutConstraint.activate([
            widthAnchor.constraint(equalToConstant: 228),
            heightAnchor.constraint(equalToConstant: 101)
        ])
        setAccessibilityElement(false)
    }

    required init?(coder: NSCoder) { nil }

    override func draw(_ dirtyRect: NSRect) {
        let body = CGRect(x: 11, y: 11, width: bounds.width - 22, height: bounds.height - 22)
        for index in (0...7).reversed() {
            let halo = body.insetBy(dx: CGFloat(-index), dy: CGFloat(-index))
            let path = NSBezierPath(roundedRect: halo, xRadius: 9 + CGFloat(index), yRadius: 9 + CGFloat(index))
            tone.withAlphaComponent(0.018 * (8 - Double(index))).setFill()
            path.fill()
        }
        let outline = NSBezierPath(roundedRect: body, xRadius: 8, yRadius: 8)
        ink(0.11, 0.16, 0.19).setFill()
        outline.fill()
        tone.withAlphaComponent(0.88).setStroke()
        outline.lineWidth = 1.5
        outline.stroke()
        let rows: [[CGFloat]] = [
            [1,1,1,1,1,1,1,1,1,1,1,1,1,2],
            [1.5,1,1,1,1,1,1,1,1,1,1,1,1,1.5],
            [1.75,1,1,1,1,1,1,1,1,1,1,1,2.25],
            [2.25,1,1,1,1,1,1,1,1,1,1,2.75],
            [1.25,1.25,1.25,6.25,1.25,1.25,1.25,1.25]
        ]
        let unit = (body.width - 16) / 15
        for (row, keys) in rows.enumerated() {
            var x = body.minX + 8
            let y = body.maxY - 18 - 13 * CGFloat(row)
            for (column, key) in keys.enumerated() {
                let path = NSBezierPath(roundedRect: CGRect(x: x, y: y, width: unit * key - 2, height: 10),
                                        xRadius: 2, yRadius: 2)
                (row == 0 && column == 0 ? tone : ink(0.22, 0.28, 0.31)).setFill()
                path.fill()
                x += unit * key
            }
        }
    }
}

final class ScrollDocument: NSView {
    override var isFlipped: Bool { true }
}

final class ValueSlider: NSSlider {
    private let changed: (Int) -> Void

    init(value: Int, range: ClosedRange<Int>, name: String, changed: @escaping (Int) -> Void) {
        self.changed = changed
        super.init(frame: .zero)
        minValue = Double(range.lowerBound)
        maxValue = Double(range.upperBound)
        integerValue = value
        isContinuous = true
        target = self
        action = #selector(update)
        setAccessibilityLabel(name)
        setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
    }

    required init?(coder: NSCoder) { nil }
    @objc private func update() { changed(integerValue) }
}

final class ColorWell: NSColorWell {
    private let changed: (NSColor) -> Void

    init(color: NSColor, changed: @escaping (NSColor) -> Void) {
        self.changed = changed
        super.init(frame: .zero)
        self.color = color
        colorWellStyle = .expanded
        isContinuous = true
        target = self
        action = #selector(update)
        setAccessibilityLabel("灯光颜色")
    }

    required init?(coder: NSCoder) { nil }
    @objc private func update() { changed(color) }
}

final class NumberField: NSTextField, NSTextFieldDelegate {
    private let range: ClosedRange<Int>
    private var lastValue: Int
    var changed: ((Int) -> Void)?

    init(value: Int, range: ClosedRange<Int>, name: String) {
        self.range = range
        lastValue = value
        super.init(frame: .zero)
        delegate = self
        alignment = .right
        font = .monospacedDigitSystemFont(ofSize: 13, weight: .medium)
        bezelStyle = .roundedBezel
        stringValue = String(value)
        toolTip = "输入 \(range.lowerBound) 至 \(range.upperBound) 的整数"
        setAccessibilityLabel(name)
        widthAnchor.constraint(equalToConstant: 54).isActive = true
    }

    required init?(coder: NSCoder) { nil }

    func display(_ value: Int) {
        lastValue = value
        textColor = .labelColor
        stringValue = String(value)
    }

    func controlTextDidChange(_ notification: Notification) {
        _ = applyInput(stringValue)
    }

    func applyInput(_ text: String) -> Bool {
        let input = text.trimmingCharacters(in: .whitespaces)
        guard input.utf8.allSatisfy({ (48...57).contains($0) }),
              let number = Int(input), range.contains(number) else {
            textColor = input.isEmpty ? .labelColor : .systemRed
            return false
        }
        textColor = .labelColor
        if number != lastValue {
            lastValue = number
            changed?(number)
        }
        return true
    }

    func controlTextDidEndEditing(_ notification: Notification) {
        display(lastValue)
    }
}
