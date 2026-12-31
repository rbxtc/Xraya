# Sidebar Switch Motion Specification: Move Only the Accent Pill (Icons / Text Fixed in Place)

Status: implementation specification (design). Scope: `M3::Sidebar` in `src/ui/M3.{h,cpp}`, and
the sidebar cases in `tests/gui/test_gui.cpp`. This document describes "what it should look like" and "how to verify it".

---

## 0. Parameter Quick Reference (Implementers Read This Table First)

| Item | Value |
| --- | --- |
| Sole animated object | Selected pill (`secondaryContainer` rounded rectangle, 56×32, corner radius 16) |
| Duration | **260 ms** |
| Position easing | `QEasingCurve::InOutCubic` (`OutBack` / `OutElastic` / `OutBounce` prohibited; no overshoot) |
| Animation start | Old item's `indicatorRect(old).top()` (or the current pill top during rapid consecutive switching) |
| Animation end | New item's `indicatorRect(new).top()` (vertical slots: `20 + 68i`) |
| Icons / text | **Completely stationary**; always positioned using the static `indicatorRect(index)` |
| Paint order | First pass draws all background pills (hover / selected); second pass draws all icons and text |
| Animations off | `Motion::enabled() == false` (or `animationsEnabled()` is false) → pill snaps into place immediately |
| Test hooks | `pillRectForItem(int)` / `activePillRect()` / `indicatorTopForTest()` / `protected virtual animationsEnabled()` |

---

## 1. Current State and Goals

### 1.1 Problem Background

Each sidebar item is a combination of a "background pill + icon + text." The user pointed out that switching items should **move only the selected accent pill** (the `secondaryContainer` rounded highlight), while icons and text must remain fixed in their respective slots. Any implementation that "slides the whole button (pill + icon + text) together" is wrong; an implementation that makes the pill static and slides a shadow instead is equally wrong.

### 1.2 Target Behavior

1. After `setCurrentIndex()` is called, **the selected pill starts sliding from the old item's position** and lands in the new item's slot after 260ms; on any animation frame, only this single pill moves.
2. **The icon and text positions of all items remain constant**: determined solely by each item's static `indicatorRect(index)`. Selection changes only alter color (icon `onSecondaryContainer`, text `onSurface`/DemiBold) and never change drawing coordinates.
3. When animations are disabled, the pill snaps into place immediately (no transition, no residue); rapid consecutive switches continue from the pill's current position.

### 1.3 Non-Goals (Explicitly Out of Scope)

- Do not add shadows, blur, or any "second layer" of drawing: the entire shadow parameter set, state members, and drawing/animation functions have already been removed from `Sidebar` (grepping finds no shadow-related symbols).
- Do not change hover visuals: hovering an unselected item still draws a `surfaceHigh` pill.
- Do not change focus visuals: `primary` 2px focus ring, and it follows the selected pill (including its animated position).
- Do not change sidebar width `kSidebarWidth = 80`, item height `kSidebarItemHeight = 64`, `kRailItemGap = 4`, `kRailTopMargin = 12`, `kRailBottomMargin = 16`, `kRailBadge = 64`.
- Do not change any `Theme` color values or add `Palette` fields.
- Do not change the drawing or geometry of the bottom status badge.
- Do not change when `currentChanged` is emitted (still synchronous with `setCurrentIndex()`; page switching is not delayed).
- Do not introduce new dependencies (use only the existing `QPainter` / `QVariantAnimation` / `QEasingCurve`).

---

## 2. Interaction Model and Timeline

### 2.1 Single Switch (0 → 1)

```text
t=0     Before setCurrentIndex(1) returns (same frame):
          oldTop = m_indicatorTop >= 0 ? m_indicatorTop : indicatorRect(0).top()
          m_current = 1
          Pill animation starts from oldTop (the pill is still drawn at the old item's position)
          Icons / text: still in their respective slots (positions have never changed)

0<t<D   t = linear time progress ∈ [0,1] (QVariantAnimation's value is t; easing comes from the curve)
        m_indicatorTop = lerp(oldTop, target top, InOutCubic(t))    // pixels
        valueChanged every frame → update()

t=D     finished: m_indicatorTop aligns to indicatorRect(m_current).top()
Sidebar returns to a pixel-for-pixel match with the state where "the new item is statically selected" (all pixels except the pill were identical throughout)
```

Key frames (D = 260ms, `InOutCubic(t) = 4t³` (t<0.5) or `1 − (−2t+2)³/2`):

| t (ms) | Progress t/D | Position pos | Pill top (px, 0→1) |
| --- | --- | --- | --- |
| 0 | 0.000 | 0.000 | 20 |
| 65 | 0.250 | 0.0625 | 24 |
| 130 | 0.500 | 0.500 | 54 |
| 195 | 0.750 | 0.9375 | 84 |
| 260 | 1.000 | 1.000 | 88 |

Key points:

- **The pill's start point is the old item's `indicatorRect` and its end point is the new item's `indicatorRect`**; only top changes, while x / width / height stay unchanged (the sidebar is a single column).
- **Icons and text do not participate in the animation**: `paintItemContent()` positions them using only `indicatorRect(index)` and never reads `m_indicatorTop`.
- The pill is not a copy of the button: it contains no icon and no text, only a rounded-rectangle highlight.

### 2.2 Paint Order (`Sidebar::paintEvent`)

```text
1. Sidebar background: p.sidebar, alpha = m_panelAlpha              (unchanged)
2. paintPills(): first pass draws only background pills
   - Unselected hovered item: surfaceHigh pill (static slot)
   - Currently selected item: secondaryContainer pill (top = animated m_indicatorTop)
   - Focus ring (if keyboard-focused): primary 2px, following the pill above
3. Icons and text for all items: for i: paintItemContent(painter, i)
   - 24×24 icon centered at indicatorRect(i).center() (static)
   - Text starts at indicatorRect(i).bottom() + 5 (static)
4. Bottom status card and status text                                    (unchanged)
```

Purpose of the two-pass drawing:

- The pill is always **below all** icons/text, so when sliding past any item it never obscures that item's icon or text;
- Icon/text coordinates come only from static slots and are independent of animation progress, structurally preventing the "copy and slide the whole button" regression.

---

## 3. Implementation Skeleton

### 3.1 `M3.h` (`Sidebar`)

```cpp
public:
    // Read-only queries: tests assert geometry and animated position against these
    QRect pillRectForItem(int index) const;   // Static slot pill rect for item index; empty if out of bounds
    QRect activePillRect() const;             // Currently drawn selected pill rect (including animated position)
    qreal indicatorTopForTest() const { return m_indicatorTop; }  // Current pill top (pixels)

protected:
    // Whether to animate the pill on item switch. Defaults to following the system motion setting;
    // GUI tests subclass this to force true so mid-animation frames can be asserted offscreen.
    virtual bool animationsEnabled() const;

private:
    void paintPills(QPainter &painter) const;          // First pass: background pills
    void paintItemContent(QPainter &painter, int index) const;  // Second pass: icons/text

    qreal m_indicatorTop = -1.0;             // Current top of selected pill (pixels)
    QVariantAnimation *m_indicatorAnim = nullptr;
```

`animationsEnabled()` must be strictly equal to:

```cpp
bool Sidebar::animationsEnabled() const { return Motion::enabled(); }
```

### 3.2 `setCurrentIndex()`

```cpp
void Sidebar::setCurrentIndex(int index)
{
    if (m_items.isEmpty())
        return;
    const int clamped = qBound(0, index, m_items.size() - 1);
    if (clamped == m_current) {
        update();
        return;
    }

    // Only the selected pill moves: icons and text are always drawn in their own static slots and do not participate in any tweening.
    const qreal oldTop = m_indicatorTop >= 0.0
                             ? m_indicatorTop
                             : static_cast<qreal>(indicatorRect(m_current).top());
    m_current = clamped;
    const qreal targetTop = static_cast<qreal>(indicatorRect(clamped).top());

    if (animationsEnabled() && isVisible() && oldTop != targetTop) {
        if (!m_indicatorAnim) {
            m_indicatorAnim = new QVariantAnimation(this);
            m_indicatorAnim->setDuration(kSidebarIndicatorMotionMs);   // 260
            m_indicatorAnim->setEasingCurve(QEasingCurve::InOutCubic);
            connect(m_indicatorAnim, &QVariantAnimation::valueChanged, this,
                    [this](const QVariant &value) {
                        m_indicatorTop = value.toReal();
                        update();
                    });
            connect(m_indicatorAnim, &QVariantAnimation::finished, this, [this] {
                m_indicatorTop = static_cast<qreal>(indicatorRect(m_current).top());
                update();
            });
        }
        // Rapid consecutive switching: stop the old animation and redirect to the latest item using the current pill position as the new start.
        m_indicatorAnim->stop();
        m_indicatorTop = oldTop;
        m_indicatorAnim->setStartValue(oldTop);
        m_indicatorAnim->setEndValue(targetTop);
        m_indicatorAnim->start();
    } else {
        if (m_indicatorAnim)
            m_indicatorAnim->stop();
        m_indicatorTop = targetTop;
    }

    update();
    emit currentChanged(m_current);
}
```

Note: **Do not** use `Motion::duration(260)` as the actual duration: it returns 0 when motion is disabled, while a test subclass may override `animationsEnabled()` to true when `Motion::enabled() == false` (offscreen); in that case, using `Motion::duration()` would collapse the animation to 0ms and the test could not capture intermediate frames. Always use `kSidebarIndicatorMotionMs` for the duration.

### 3.3 Two-Pass Drawing

```cpp
void Sidebar::paintPills(QPainter &painter) const
{
    if (m_items.isEmpty())
        return;
    const Theme::Palette &p = Theme::palette();
    const qreal pillTop = m_indicatorTop >= 0.0
                              ? m_indicatorTop
                              : static_cast<qreal>(indicatorRect(m_current).top());

    for (int i = 0; i < m_items.size(); ++i) {
        const bool selected = i == m_current;
        const bool hovered = i == m_hover;
        if (!selected && !hovered)
            continue;

        QRect pill = indicatorRect(i);
        if (selected)
            pill.moveTop(qRound(pillTop));

        painter.setPen(Qt::NoPen);
        painter.setBrush(selected ? p.secondaryContainer : p.surfaceHigh);
        painter.drawRoundedRect(pill, 16, 16);

        if (selected && hasFocus() && m_focusVisible) {
            painter.setBrush(Qt::NoBrush);
            painter.setPen(QPen(p.primary, 2.0));
            painter.drawRoundedRect(pill.adjusted(-2, -2, 2, 2), 18, 18);
        }
    }
}

void Sidebar::paintItemContent(QPainter &painter, int index) const
{
    const Theme::Palette &p = Theme::palette();
    const bool selected = index == m_current;
    // Icons and text are always positioned using the static slot indicatorRect(index), never following the animated pill.
    const QRect slot = indicatorRect(index);
    ...
    // 24×24 icon centered at slot.center(); text starts at slot.bottom() + 5 with height 14.
}
```

In `paintEvent()`: `paintPills(painter)` → `for (i) paintItemContent(painter, i)`.

---

## 4. Edge Cases and State Machine

### 4.1 Animations Off (`Motion::enabled() == false`)

Trigger conditions: `XRAYA_REDUCED_MOTION` is set, or the platform is `offscreen` and `XRAYA_FORCE_MOTION` is not set (`src/support/Motion.h`).

Behavior:

- Do not create or start an animation;
- Set `m_indicatorTop` directly to the new item's `indicatorRect().top()`;
- The switch result is pixel-for-pixel identical to the static render of "selecting the new item from the start" (except that the pill is on a different item).
- On first display / at rest, `m_indicatorTop` matches the currently selected slot.

### 4.2 Rapid Consecutive Switching

Calling `setCurrentIndex()` again while an animation is in progress:

1. Read the current `m_indicatorTop` (the actual intermediate pixel value);
2. `m_indicatorAnim->stop()`;
3. Use the "current pill position" as the new start and the latest item as the target, and start a fresh full 260ms animation;
4. There are no two parallel animations: the same `QVariantAnimation` object is reused, and after `stop()` the old target's `finished` will not fire again.

### 4.3 Window Resize / Size Changes

- Vertical slot top is determined only by item index and fixed item height (`20 + 68i`), regardless of widget width or height, so the in-progress animation's progress and target remain valid, and repainting fits the latest width.
- When no animation is active, `resizeEvent()` synchronizes `m_indicatorTop` to `indicatorRect(m_current).top()`, ensuring no offset after first display / resize.
- The animation object is **not destroyed**; it is reused for the next switch; only the position state is cleared/reset.

### 4.4 Other

| Scenario | Behavior |
| --- | --- |
| `setCurrentIndex()` called with the same index | Returns after `update()` without moving the pill |
| `addItem()` changes the item count | Stops any in-progress animation, and `m_indicatorTop` settles to the currently selected slot |
| Switching items while widget is not visible (`!isVisible()`) | Does not start an animation; snaps into place immediately, avoiding a hidden-period animation playing back after display |
| Theme switch via `refreshTheme()` | Only `update()`; the pill uses the new theme's `secondaryContainer` |
| Dimming via `setPanelAlpha()` | Fades along with the background (the pill itself is opaque; panel alpha affects only the background) |
| Only 1 item | Always "start ≈ end"; no animation |
| Keyboard ↑/↓/Home/End | Uses the same `setCurrentIndex()`, with identical behavior |

---

## 5. Test Hooks and GUI Verification Plan

### 5.1 Hooks

```cpp
class Sidebar : public QWidget {
    // ...
public:
    QRect pillRectForItem(int index) const;   // Static slot (= indicatorRect(index))
    QRect activePillRect() const;             // Currently drawn selected pill rect (including animated position)
    qreal indicatorTopForTest() const;        // Current pill top (pixels)
protected:
    virtual bool animationsEnabled() const;   // Defaults to return Motion::enabled();
};
```

- `protected virtual` (an ordinary virtual function, not a slot, and independent of `Q_OBJECT`), so subclasses can override it;
- The default implementation must be strictly equal to `Motion::enabled()`, ensuring production behavior is unchanged;
- **Do not** drive tests with the `XRAYA_FORCE_MOTION` environment variable: inside `Motion::enabled()` it is a `static const bool`, cached after the first call in the process, so `qputenv` later inside a test function is unreliable; subclass overriding is the only stable approach.

### 5.2 Tests (Append to `tests/gui/test_gui.cpp`)

Tests use a **separately constructed Sidebar subclass** (`PillProbeSidebar`) and do not depend on `MainWindow` (`navList` is a base-class instance, so an override cannot be injected).

Geometry baseline (`QT_SCALE_FACTOR=1`, `QT_QPA_PLATFORM=offscreen`):

| Quantity | Formula | i=0 | i=1 | i=3 |
| --- | --- | --- | --- | --- |
| `itemRect(i)` | `(4, 12+68i, width()-8, 64)` | (4,12) | (4,80) | (4,216) |
| `pillRectForItem(i)` | `y = 20+68i`, `56×32` | (…,20) | (…,88) | (…,224) |
| Pill sampling point | `pill.left()+7`, `pill.center().y()` | — | — | — |

> **Do not sample color at the pill's exact center**: the 24×24 icon is centered there, so the center point falls inside the icon area and may sample glyph pixels. Always sample the pill color at a position such as `pill.left()+7` that is inside the fill but outside the icon.

**Glyph bounding-box criterion**: The core pixels of `tintedPixmap` and `drawText` are exact foreground colors; matching exact colors (±2) yields a stable shape independent of background color and pill color. As the pill passes, it changes only the underlying color, not the set of pixels covered by glyphs, so the bounding boxes can directly determine "whether icons/text have shifted."

#### Case 1: `sidebarSwitchMovesOnlyPill` (State Machine + Full Pipeline)

Covers:

1. Static baseline: the pill is in the selected slot; every item's icon/text bounding box is non-empty;
2. **Same frame** (without advancing the event loop): the pill is still at the old item (`activePillRect() == pillRectForItem(old)`, old-item sample is `secondaryContainer`), there is no pill at the new item's position, and the global pill pixel count is ≤ 1800 (only one pill allowed); before and after toggling the selection state (old item selected → unselected, new item vice versa), the icon and text glyph bounding boxes are completely identical; only colors change, positions do not;
3. **Mid-animation** t=130ms: `indicatorTopForTest()` == 54 (`InOutCubic(0.5)=0.5`), `activePillRect().top()` is between the old/new slots, both the old and new slots return to the background, and the pill pixel count is ≤ 1800 (still only one pill); the icon/text bounding boxes of all 5 items are exactly the same as at t=0;
4. **End**: `activePillRect() == pillRectForItem(new)`, the new item is `secondaryContainer`, the old item returns to the `sidebar` background, and the icon/text bounding boxes are the same as at t=0;
5. **Rapid consecutive switching**: switch from item 1 to item 4 during the animation; the continued position differs from before the switch by ≤ 12px and is not equal to the previous target item's slot (proving continuation from the current position); finally `currentIndex()==4` and only item 4 has a pill;
6. **Animations off**: after `forceAnimations(false)`, the pill snaps into place immediately with no animation residue;
7. **Default path**: an un-overridden `M3::Sidebar` strictly follows `Motion::enabled()`;
8. **hover / focus**: hover remains `surfaceHigh`; the focus ring remains `primary` and follows the selected pill.
   The focus section is platform-adaptive: when `QTest::qWaitForWindowActive()` fails or `!isActiveWindow()`, `QSKIP` (Wayland does not grant client window activation); under offscreen / X11, the strong assertions still run.

#### Case 2: `sidebarPillMotionPixelAssertions` (Independent Pixel Regression A–D)

Does not reuse Case 1's state-machine assertions; captures and samples a freshly constructed Sidebar directly:

- A Same frame: the pill is at the old item (`secondaryContainer`), the new item is background, and the pill pixel count is ≤ 1800;
- B Mid-animation (130ms): the pill is between the two slots, both old/new slots are background, the pill pixel count is ≤ 1800, and the icon/text bounding boxes of the 5 items are exactly the same as at t=0 (when the pill passes over the text band of item 0, the text remains fully visible);
- C End: `activePillRect()==pillRectForItem(new)`, the old slot returns to background, the old item's pill area has `countNear(secondaryContainer) == 0`, and the icon/text bounding boxes are unchanged;
- D 3 consecutive switches: finally only the last item has a pill; item positions 0–3 are all background, and the pill area has zero pixels.

#### Registration and Execution

- Add **both** slot functions to `GuiWiringTest`'s `private slots`: `sidebarSwitchMovesOnlyPill` and `sidebarPillMotionPixelAssertions`;
- **Do not** add them to `XRAYA_HIDPI_LAYOUT_TESTS` (`CMakeLists.txt`); pixel-coordinate assertions hold only under `QT_SCALE_FACTOR=1`;
- Run: `cmake --build build && ctest --test-dir build -R xraya_gui_tests --output-on-failure`.

---

## 6. Acceptance Checklist

Implementer self-check (each item must be supported by evidence in the diff or tests):

- [ ] On item switch, the `secondaryContainer` rounded pill (56×32) slides from the old item's `indicatorRect().top()` to the new item's, over 260ms with `QEasingCurve::InOutCubic`, with no `OutBack` overshoot.
- [ ] `paintItemContent()` positions icons and text using only the static `indicatorRect(index)` and **does not read** `m_indicatorTop`; on any animation frame, the glyph bounding boxes of all items' icons/text remain unchanged.
- [ ] `paintEvent()` uses two-pass drawing: first `paintPills()` (including hover and selected pills), then all `paintItemContent()`; pills are always below icons and text.
- [ ] The focus ring follows the selected pill (using the animated pill rect `adjusted(-2,-2,2,2)`) and remains `primary` 2px.
- [ ] The shadow mechanism is completely removed: grepping `src/` and `tests/` finds no shadow-related symbols (drawing functions, animation functions, state members, constants).
- [ ] In `setCurrentIndex()`, after `m_current` is updated, the pill starts sliding from `oldTop`; `currentChanged` is still emitted synchronously.
- [ ] When `Motion::enabled()` / `animationsEnabled()` is false, the pill snaps into place immediately with no animation residue.
- [ ] Rapid consecutive switching continues from the current pill position, no two animations appear, and it finally stops at the last selected item.
- [ ] After resize at rest, `m_indicatorTop` aligns with the current slot; repainting during animation fits the latest geometry.
- [ ] Sidebar width/item height/hover/focus/status badge/Theme colors are unchanged (supported by `git diff`).
- [ ] The **2** new/rewritten GUI cases (`sidebarSwitchMovesOnlyPill`, `sidebarPillMotionPixelAssertions`) all pass and are not added to the HiDPI test set.

---

## 7. Risks and Trade-offs

| Risk | Trade-off |
| --- | --- |
| The pill passes over other items' text bands as it slides between two items | Two-pass drawing guarantees the pill is beneath text, keeping text always readable; Case B guards this with "text bounding boxes unchanged" |
| Pill position jumps during rapid consecutive switching | Redirect using the current `m_indicatorTop` as the starting point; the case asserts the continued position differs from before the switch by ≤ 12px |
| With animations off, the pill stays at the old position | The `else` branch directly sets `m_indicatorTop = targetTop` and stops the animation; covered by the case |
| Regression where icons/text follow the pill ("copying the whole button") | The case compares glyph bounding boxes item by item for all 5 items' icons/text; any shift fails (verified by injecting the regression) |
| Regression where the pill snaps into place (does not slide) | The case asserts that on the same frame the pill is still at the old item and `activePillRect()==old slot` (verified by injecting the regression) |
