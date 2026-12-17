import QtQuick 2.9
import QtQuick.Controls
import "../theme"

// 左侧分类导航。窄窗口时 compact 置真，变成横向 tab 条。
//
// 焦点模型：每一项都在 Tab 焦点链里（设置页的手柄上下键发的就是 Tab / Shift+Tab），
// 所以「上下走分类」是白送的。移动焦点本身不切分类 —— 切分类要按 A（Space）或
// 朝内容区的方向键，这样浏览分类不会把右边的内容翻来翻去。
//
// 根节点是 MouseArea，只为了接滚轮事件（新 Qt 里 Item 没有 onWheel 了）。
// 它不接收任何鼠标按键，点击、悬停和拖拽都还是 ListView 和代理自己的。
MouseArea {
    id: rail

    acceptedButtons: Qt.NoButton

    property var categories: []
    property string currentCategory: ""
    property bool compact: false

    // 焦点是否落在分类栏里。ListView 本身是焦点域，所以它的 activeFocus
    // 在任意一个代理持焦时都为真。
    readonly property bool railFocused: list.activeFocus

    signal categoryPicked(string category)
    // 用户在分类栏里确认了选择，希望焦点进到右边的内容区
    signal contentRequested()

    function step(delta) {
        var index = indexOf(currentCategory)
        if (index < 0) {
            return
        }
        var next = index + delta
        if (next < 0) {
            next = categories.length - 1
        }
        else if (next >= categories.length) {
            next = 0
        }
        categoryPicked(categories[next].key)
    }

    function indexOf(key) {
        for (var i = 0; i < categories.length; i++) {
            if (categories[i].key === key) {
                return i
            }
        }
        return -1
    }

    function ensureCurrentVisible() {
        var index = indexOf(currentCategory)
        if (index < 0) {
            return
        }

        list.currentIndex = index
        list.positionViewAtIndex(index, ListView.Contain)
    }

    onCurrentCategoryChanged: Qt.callLater(ensureCurrentVisible)
    onCompactChanged: Qt.callLater(ensureCurrentVisible)
    onCategoriesChanged: Qt.callLater(ensureCurrentVisible)

    // 把焦点放到当前分类那一项上。进入设置页、以及从内容区按 B 退回来时用。
    function focusCurrent() {
        var index = indexOf(currentCategory)
        if (index < 0) {
            index = 0
        }
        list.currentIndex = index
        list.positionViewAtIndex(index, ListView.Contain)

        if (!focusIndex(index)) {
            // 刚进页面时代理还没排版出来，下一帧再试一次
            Qt.callLater(focusIndex, index)
        }
    }

    // 聚焦第 index 项，返回是否成功（代理可能还没实例化）
    function focusIndex(index) {
        var item = list.itemAtIndex(index)
        if (item) {
            item.forceActiveFocus(Qt.TabFocusReason)
        }
        return !!item
    }

    implicitHeight: compact ? 46 : 0

    // 横向 tab 条是只认横向滚动的 ListView，普通鼠标的竖向滚轮会被它原样放行上来。
    // 这里把纯竖向的滚动换成横向位移，否则后面的分类用鼠标滚轮根本滚不到。
    // 带横向分量的（触控板横扫、倾斜滚轮）ListView 自己已经处理，不重复接；
    // 竖排时竖向滚轮本来就该归 ListView。
    onWheel: function(wheel) {
        if (!compact || wheel.angleDelta.x !== 0 || wheel.pixelDelta.x !== 0) {
            wheel.accepted = false
            return
        }
        var pixels = wheel.pixelDelta.y !== 0 ? wheel.pixelDelta.y : wheel.angleDelta.y * 0.6
        // 边界跟着 ListView 的原点走：标签宽度随文字变化，切换语言或分类之后
        // originX 可能不是 0，再按 0 起算会在起点挡住第一项、在终点露出空白。
        var startX = list.originX
        var endX = list.originX + Math.max(0, list.contentWidth - list.width)
        list.cancelFlick()
        list.contentX = Math.max(startX, Math.min(endX, list.contentX - pixels))
    }

    ListView {
        id: list
        anchors.fill: parent
        orientation: rail.compact ? ListView.Horizontal : ListView.Vertical
        spacing: Theme.spaceXs
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        model: rail.categories

        onWidthChanged: {
            if (rail.compact) {
                Qt.callLater(rail.ensureCurrentVisible)
            }
        }

        // 方向键由代理自己处理（要区分横竖两种排布），ListView 别再抢一遍
        keyNavigationEnabled: false

        delegate: ItemDelegate {
            id: item
            Accessible.name: modelData.title

            readonly property bool current: modelData.key === rail.currentCategory

            // 关掉 FluentWinUI3 那圈白色圆角双环，焦点由下面背景的 2px accent
            // 描边表达。详见 theme/FocusRing.qml 的注释。
            readonly property Item __focusFrameTarget: null

            width: rail.compact ? Math.max(96, label.implicitWidth + Theme.spaceXl + Theme.spaceLg) : list.width
            // 子项高度固定 42：比行标题的自然高度高，保证足够的点击/手柄目标。
            // 12 个子项连间距共 548px，比 640 高的首启窗口分类栏（约 508px）多出约一项，
            // 这种矮窗口下分类栏允许滚动，当前项会自动滚入视野。
            height: rail.compact ? list.height : Math.max(42, label.implicitHeight + topPadding + bottomPadding)
            padding: Theme.spaceSm
            // 只压扁上下内边距，横向留白和搜索框的对齐关系保持不变。
            topPadding: Theme.spaceXs
            bottomPadding: Theme.spaceXs

            // 进焦点链。设置页的手柄上下键 = Tab / Shift+Tab，所以这一行就等于
            // 「上下能走到分类栏」。ItemDelegate 默认是 NoFocus，改成 StrongFocus
            // 之后 Tab 和鼠标点击都会把焦点带过来（Control 会顺带打开
            // activeFocusOnTab）。
            focusPolicy: Qt.StrongFocus

            onClicked: rail.categoryPicked(modelData.key)

            // 焦点落到哪一项，ListView 的 currentIndex 就跟到哪 —— 只是同步高亮，
            // 不切分类。
            onActiveFocusChanged: {
                if (activeFocus) {
                    list.currentIndex = index
                }
            }

            // 确认这一项并把焦点交给内容区
            function activate() {
                rail.categoryPicked(modelData.key)
                rail.contentRequested()
            }

            function moveFocus(forward) {
                nextItemInFocusChain(forward).forceActiveFocus(Qt.TabFocusReason)
            }

            Keys.onReturnPressed: activate()
            Keys.onEnterPressed: activate()
            // 手柄 A 在 UI 导航模式下发的是 Space
            Keys.onSpacePressed: activate()

            // 方向键按实际排布走：竖着的 rail 上下换项、右进内容；
            // 横着的 tab 条左右换项、下进内容。
            Keys.onUpPressed:    if (!rail.compact) moveFocus(false)
            Keys.onLeftPressed:  if (rail.compact)  moveFocus(false)
            Keys.onDownPressed:  rail.compact ? activate() : moveFocus(true)
            Keys.onRightPressed: rail.compact ? moveFocus(true) : activate()

            // 方角 + 当前项左侧一条 accent 粗条（横向 tab 条时改成底部一条）。
            // 原来靠一圈描边表示当前项，方角化之后描边和卡片边框太像，粗条读起来更明确。
            //
            // 「当前分类」和「焦点在哪」是两件事，必须分开表达：粗条 + 软填充表示
            // 当前分类，一圈亮描边表示焦点。只用键盘/手柄来的焦点才画描边
            // （visualFocus），鼠标点一下不该冒出个框。
            //
            // 描边用 2px accent，和全应用的焦点表达统一（以前这里是 1px 白，
            // 各处焦点框粗细和颜色都不一样，看着像三套设计）。
            background: Rectangle {
                radius: 0
                color: item.current ? Theme.accentSoft
                                    : (item.hovered || item.visualFocus ? Theme.surface2 : "transparent")
                border.width: item.visualFocus ? 2 : 0
                border.color: Theme.accent

                Rectangle {
                    anchors {
                        left: parent.left
                        top: parent.top
                        bottom: parent.bottom
                    }
                    width: (item.current && !rail.compact) ? Theme.accentBar : 0
                    visible: width > 0
                    color: Theme.accent
                }

                Rectangle {
                    anchors {
                        left: parent.left
                        right: parent.right
                        bottom: parent.bottom
                    }
                    height: (item.current && rail.compact) ? Theme.accentBar : 0
                    visible: height > 0
                    color: Theme.accent
                }

                Behavior on color {
                    ColorAnimation { duration: Theme.durFast }
                }
            }

            contentItem: Item {
                id: label
                implicitWidth: Theme.spaceMd + categoryIcon.width + Theme.spaceSm + categoryText.implicitWidth
                implicitHeight: Math.max(categoryIcon.height, categoryText.implicitHeight)

                Image {
                    id: categoryIcon
                    x: Theme.spaceMd
                    anchors.verticalCenter: parent.verticalCenter
                    source: modelData.icon
                    // 按 2x 栅格化，Retina 上才不会糊
                    sourceSize.width: 18
                    sourceSize.height: 18
                    width: 18
                    height: 18
                    // 图标本身是白的，靠透明度区分选中与否
                    opacity: item.current ? 1.0 : 0.6

                    Behavior on opacity {
                        NumberAnimation { duration: Theme.durFast }
                    }
                }

                Text {
                    id: categoryText
                    x: categoryIcon.x + categoryIcon.width + Theme.spaceSm
                    width: Math.max(0, parent.width - x)
                    anchors.verticalCenter: parent.verticalCenter
                    text: modelData.title
                    color: item.current ? Theme.text : Theme.textDim
                    font.family: Theme.fontSans
                    font.pointSize: Theme.fontRowTitle
                    font.weight: item.current ? Font.ExtraBold : Font.Medium
                    font.capitalization: Font.AllUppercase
                    font.letterSpacing: Theme.tracking(Theme.fontRowTitle, 0.06)
                    wrapMode: rail.compact ? Text.NoWrap : Text.Wrap
                    elide: Text.ElideRight
                }
            }
        }
    }
}
