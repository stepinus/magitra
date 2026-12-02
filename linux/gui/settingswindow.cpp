#include "settingswindow.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QIcon>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QScrollArea>
#include <QSlider>
#include <QStackedWidget>
#include <QVBoxLayout>
#include <cmath>

#include "launcherwindow.h"

static const char *const kFooterText = "Настройки сохраняются сразу и применяются без перезапуска.";

static QLabel *textLabel(const QString &text, bool dim = false)
{
    auto *l = new QLabel(text);
    l->setWordWrap(true);
    if (dim) l->setStyleSheet(QStringLiteral("color: gray;"));
    return l;
}

static QString multiplier(int v)
{
    return QStringLiteral("%1×").arg(std::pow(2.0, (v - 50) / 25.0), 0, 'f', 2);
}

static QString plain(int v)
{
    return QString::number(v);
}

SettingsWindow::SettingsWindow(QWidget *parent) : QWidget(parent)
{
    setWindowTitle(QStringLiteral("Настройки MAGITRA"));
    setWindowIcon(QIcon(QStringLiteral(":/magitra.png")));
    resize(900, 640);
    setMinimumSize(720, 480);

    m_cfg.load(Gui::agentConfPath());
    m_items = Gui::loadLauncherItems(Gui::launcherConfPath(), &m_showBrowser);

    m_saveTimer.setSingleShot(true);
    m_saveTimer.setInterval(150);
    connect(&m_saveTimer, &QTimer::timeout, this, [this] { saveNow(); });

    auto *root = new QHBoxLayout(this);
    auto *side = new QVBoxLayout;
    auto *title = new QLabel(QStringLiteral("MAGITRA"));
    QFont f = title->font();
    f.setPointSize(f.pointSize() + 6);
    f.setBold(true);
    title->setFont(f);
    side->addWidget(title);
    side->addWidget(textLabel(QStringLiteral("Настройки Magic Trackpad"), true));
    m_nav = new QListWidget;
    m_nav->setFixedWidth(180);
    side->addWidget(m_nav, 1);
    root->addLayout(side);

    auto *right = new QVBoxLayout;
    m_pages = new QStackedWidget;
    right->addWidget(m_pages, 1);
    m_footer = textLabel(QString::fromUtf8(kFooterText), true);
    right->addWidget(m_footer);
    root->addLayout(right, 1);

    pointerPage();
    clickPage();
    hapticPage();
    gesturePage();
    keysPage();
    launcherPage();
    generalPage();

    connect(m_nav, &QListWidget::currentRowChanged, m_pages, &QStackedWidget::setCurrentIndex);
    m_nav->setCurrentRow(0);

    m_statusTimer.setInterval(2000);
    connect(&m_statusTimer, &QTimer::timeout, this, [this] { updateAgentStatus(); });
    m_statusTimer.start();
    updateAgentStatus();
}

// ---- 部品 ----

QVBoxLayout *SettingsWindow::newPage(const QString &nav, const QString &title, const QString &description)
{
    m_nav->addItem(nav);
    auto *scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto *body = new QWidget;
    auto *lay = new QVBoxLayout(body);
    auto *t = new QLabel(title);
    QFont f = t->font();
    f.setPointSize(f.pointSize() + 8);
    f.setBold(true);
    t->setFont(f);
    lay->addWidget(t);
    if (!description.isEmpty()) lay->addWidget(textLabel(description, true));
    scroll->setWidget(body);
    m_pages->addWidget(scroll);
    return lay;
}

QWidget *SettingsWindow::card(const QString &title, const QString &description, QLayout *body)
{
    auto *box = new QGroupBox(title);
    auto *lay = new QVBoxLayout(box);
    if (!description.isEmpty()) lay->addWidget(textLabel(description, true));
    lay->addLayout(body);
    return box;
}

// 左右の言葉つきスライダー。動かすたびに保存する。右端の「既定」ボタンで、このスライダーだけを既定値に戻す
QWidget *SettingsWindow::sliderRow(const QString &name, const QString &left, const QString &right, std::function<QString(int)> text)
{
    const Gui::IntSpec *spec = Gui::findIntSpec(name);
    auto *w = new QWidget;
    auto *h = new QHBoxLayout(w);
    h->setContentsMargins(0, 0, 0, 0);
    auto *slider = new QSlider(Qt::Horizontal);
    slider->setRange(spec->min, spec->max);
    slider->setValue(m_cfg.getInt(name));
    auto *value = new QLabel;
    value->setMinimumWidth(70);
    value->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    auto *reset = new QPushButton(QStringLiteral("По умолчанию"));
    auto refresh = [=] {
        const int v = slider->value();
        value->setText(text(v));
        reset->setEnabled(v != spec->def);
        reset->setToolTip(QStringLiteral("По умолчанию (") + text(spec->def) + QStringLiteral(") сбросить"));
    };
    refresh();
    connect(slider, &QSlider::valueChanged, this, [=](int v) {
        refresh();
        m_cfg.setInt(name, v);
        scheduleSave();
    });
    connect(reset, &QPushButton::clicked, slider, [=] { slider->setValue(spec->def); });
    m_resetters[name] = [=] { slider->setValue(spec->def); };
    h->addWidget(new QLabel(left));
    h->addWidget(slider, 1);
    h->addWidget(new QLabel(right));
    h->addWidget(value);
    h->addWidget(reset);
    return w;
}

// スイッチ（オン・オフ）。切り替えるたびに保存する
QWidget *SettingsWindow::toggle(const QString &label, const QString &name)
{
    const Gui::IntSpec *spec = Gui::findIntSpec(name);
    auto *c = new QCheckBox(label);
    c->setChecked(m_cfg.getInt(name) != 0);
    connect(c, &QCheckBox::toggled, this, [=](bool on) {
        m_cfg.setInt(name, on ? 1 : 0);
        scheduleSave();
    });
    m_resetters[name] = [=] { c->setChecked(spec->def != 0); };
    return c;
}

QWidget *SettingsWindow::actionPicker(const QString &name)
{
    const Gui::IntSpec *spec = Gui::findIntSpec(name);
    auto *box = new QComboBox;
    for (int id = 0; id < Gui::kActionCount; id++) box->addItem(Gui::actionLabel(id), id);
    box->setCurrentIndex(m_cfg.getInt(name));
    connect(box, &QComboBox::currentIndexChanged, this, [=](int index) {
        m_cfg.setInt(name, box->itemData(index).toInt());
        scheduleSave();
    });
    m_resetters[name] = [=] { box->setCurrentIndex(spec->def); };
    return box;
}

// ---- 各ページ ----

void SettingsWindow::pointerPage()
{
    QVBoxLayout *p = newPage(QStringLiteral("Указатель"), QStringLiteral("Указатель и прокрутка"),
                             QStringLiteral("Настройка движения указателя одним пальцем и прокрутки/масштаба двумя."));

    auto *pointer = new QVBoxLayout;
    pointer->addWidget(sliderRow(QStringLiteral("PointerSpeed"), QStringLiteral("Медленно"), QStringLiteral("Быстро"), multiplier));
    pointer->addWidget(new QLabel(QStringLiteral("Ускорение (насколько дальше уходит указатель при быстром движении)")));
    pointer->addWidget(sliderRow(QStringLiteral("PointerAccel"), QStringLiteral("Нет"), QStringLiteral("Сильно"),
                                 [](int v) { return QString::number(v / 10.0, 'f', 1); }));
    p->addWidget(card(QStringLiteral("Скорость указателя"),
                      QStringLiteral("Центр — скорость по умолчанию. Каждые 25 делений удваивают (или вдвое уменьшают) её."), pointer));

    auto *scroll = new QVBoxLayout;
    scroll->addWidget(sliderRow(QStringLiteral("ScrollSpeed"), QStringLiteral("Медленно"), QStringLiteral("Быстро"), multiplier));
    scroll->addWidget(toggle(QStringLiteral("Натуральная прокрутка (как в Mac: содержимое движется за пальцами)"), QStringLiteral("NaturalScroll")));
    p->addWidget(card(QStringLiteral("Прокрутка"), QString(), scroll));

    auto *inertia = new QVBoxLayout;
    inertia->addWidget(toggle(QStringLiteral("Инерционная прокрутка"), QStringLiteral("Inertia")));
    inertia->addWidget(new QLabel(QStringLiteral("Длина скольжения")));
    inertia->addWidget(sliderRow(QStringLiteral("InertiaGlide"), QStringLiteral("Коротко"), QStringLiteral("Долго"),
                                 [](int v) { return QStringLiteral("%1 с").arg(0.4 * std::pow(2.0, (v - 50) / 50.0), 0, 'f', 2); }));
    p->addWidget(card(QStringLiteral("Инерционная прокрутка"),
                      QStringLiteral("Свайп двумя пальцами с отпусканием продолжает прокрутку по инерции. Касание её останавливает."), inertia));

    auto *pinch = new QVBoxLayout;
    pinch->addWidget(toggle(QStringLiteral("Масштабирование пинчем"), QStringLiteral("Pinch")));
    pinch->addWidget(new QLabel(QStringLiteral("Двойной тап двумя пальцами (два лёгких касания без продавливания)")));
    pinch->addWidget(actionPicker(QStringLiteral("TwoFingerDoubleTap")));
    pinch->addWidget(new QLabel(QStringLiteral("Интервал двойного тапа")));
    pinch->addWidget(sliderRow(QStringLiteral("DoubleTapInterval"), QStringLiteral("Быстрый тап"), QStringLiteral("Можно медленно"),
                               [](int v) { return QStringLiteral("%1 с").arg(v / 1000.0, 0, 'f', 2); }));
    pinch->addWidget(textLabel(QStringLiteral("«Сброс масштаба» отправляет Ctrl+0. В браузере и файловом менеджере масштаб вернётся к исходному, но"
                                              "В некоторых приложениях действие будет другим."), true));
    p->addWidget(card(QStringLiteral("Пинч"),
                      QStringLiteral("Разведение двух пальцев — увеличение, сведение — уменьшение (отправляется как Ctrl + колесо, работает в браузере и т.п.)."), pinch));
    p->addStretch(1);
}

void SettingsWindow::clickPage()
{
    QVBoxLayout *p = newPage(QStringLiteral("Клик"), QStringLiteral("Клик и Force Touch"),
                             QStringLiteral("Продавливание одним пальцем — левый клик, двумя — правый."));

    auto *force = new QVBoxLayout;
    force->addWidget(toggle(QStringLiteral("Использовать Force Touch"), QStringLiteral("ForceTouch")));
    force->addWidget(new QLabel(QStringLiteral("Сила нажатия для срабатывания")));
    force->addWidget(sliderRow(QStringLiteral("ForceThreshold"), QStringLiteral("Легко"), QStringLiteral("Сильно"), plain));
    auto *assign = new QHBoxLayout;
    assign->addWidget(new QLabel(QStringLiteral("Действие при сильном нажатии")), 1);
    assign->addWidget(actionPicker(QStringLiteral("ForceAction")));
    force->addLayout(assign);
    p->addWidget(card(QStringLiteral("Force Touch"),
                      QStringLiteral("Нажмите одним пальцем и сразу продавите сильнее — трекпад даст отклик и выполнит назначенное действие."
                                     "Для распознавания обычный клик подтверждается с задержкой до 0,15 с."
                                     "Если, нажав, вести палец — это перетаскивание, а не Force Touch."), force));
    p->addStretch(1);
}

void SettingsWindow::hapticPage()
{
    QVBoxLayout *p = newPage(QStringLiteral("Вибрация"), QStringLiteral("Вибрация"),
                             QStringLiteral("Отклик вибрации при срабатывании Force Touch. Верхний предел ограничен безопасным по открытым данным диапазоном."));

    auto *feel = new QVBoxLayout;
    feel->addWidget(new QLabel(QStringLiteral("Сила")));
    feel->addWidget(sliderRow(QStringLiteral("HapticStrength"), QStringLiteral("Слабо"), QStringLiteral("Сильно"), plain));
    feel->addWidget(new QLabel(QStringLiteral("Резкость (характер вибрации)")));
    feel->addWidget(sliderRow(QStringLiteral("HapticSharpness"), QStringLiteral("Мягко"), QStringLiteral("Резко"), plain));
    feel->addWidget(new QLabel(QStringLiteral("Вес")));
    feel->addWidget(sliderRow(QStringLiteral("HapticDepth"), QStringLiteral("Легко"), QStringLiteral("Тяжело"), plain));

    auto *buttons = new QHBoxLayout;
    auto *test = new QPushButton(QStringLiteral("Проверить"));
    auto *reset = new QPushButton(QStringLiteral("Сбросить"));
    auto *result = new QLabel;
    buttons->addWidget(test);
    buttons->addWidget(reset);
    buttons->addWidget(result, 1);
    feel->addLayout(buttons);
    connect(test, &QPushButton::clicked, this, [this, result] {
        const bool ok = m_client.haptic(m_cfg.getInt(QStringLiteral("HapticStrength")), m_cfg.getInt(QStringLiteral("HapticSharpness")),
                                        m_cfg.getInt(QStringLiteral("HapticDepth")));
        result->setText(ok ? QStringLiteral("Вибрация отправлена.")
                           : (m_client.status().running ? QStringLiteral("Не удалось воспроизвести (проверьте подключение и повторите через пару секунд).")
                                                        : QStringLiteral("Фоновая программа не запущена.")));
    });
    connect(reset, &QPushButton::clicked, this, [this] {
        for (const char *n : { "HapticStrength", "HapticSharpness", "HapticDepth" }) m_resetters[QString::fromLatin1(n)]();
    });
    p->addWidget(card(QStringLiteral("Вибрация Force Touch"), QStringLiteral("«Проверить» заставит трекпад вибрировать. Держите палец легко на поверхности."), feel));
    p->addStretch(1);
}

void SettingsWindow::gesturePage()
{
    QVBoxLayout *p = newPage(QStringLiteral("Жесты"), QStringLiteral("Жесты"),
                             QStringLiteral("На жесты тремя и четырьмя пальцами можно назначить любые действия. Один свайп примерно на 1 см — одно срабатывание."));

    auto *onoff = new QVBoxLayout;
    onoff->addWidget(toggle(QStringLiteral("Жесты 3 и 4 пальцами"), QStringLiteral("Gestures")));
    p->addWidget(card(QStringLiteral("Жесты"), QString(), onoff));

    const QStringList dirs = { QStringLiteral("Left"), QStringLiteral("Right"), QStringLiteral("Up"), QStringLiteral("Down") };
    const QStringList dirNames = { QStringLiteral("← Свайп влево"), QStringLiteral("→ Свайп вправо"), QStringLiteral("↑ Свайп вверх (от себя)"),
                                   QStringLiteral("↓ Свайп вниз (к себе)") };
    for (int fingers = 3; fingers <= 4; fingers++) {
        auto *g = new QGridLayout;
        g->setColumnStretch(0, 1);
        for (int d = 0; d < 4; d++) {
            g->addWidget(new QLabel(dirNames[d]), d, 0);
            g->addWidget(actionPicker(QStringLiteral("Swipe%1%2").arg(fingers).arg(dirs[d])), d, 1);
        }
        p->addWidget(card(QStringLiteral("%1 пал.").arg(fingers),
                          fingers == 3 ? QStringLiteral("По умолчанию: влево/вправо — рабочие столы, вверх — обзор задач, вниз — показать рабочий стол (как в Mac)")
                                       : QStringLiteral("По умолчанию: влево/вправо — переключение приложений, вверх — лаунчер, вниз свободно."),
                          g));
    }
    p->addStretch(1);
}

// 操作ごとに送るキーを変える（Linux だけ）。空にすると既定（プロファイルの表）に戻る
void SettingsWindow::keysPage()
{
    QVBoxLayout *p = newPage(QStringLiteral("Клавиши действий"), QStringLiteral("Клавиши действий"),
                             QStringLiteral("Меняет клавиши, отправляемые при действии. Пустое поле — значение по умолчанию."
                                            "Пишите через + (ctrl+alt+right) или exec:команда для внешней команды."));
    auto *g = new QGridLayout;
    g->setColumnStretch(1, 1);
    int row = 0;
    for (const Gui::KeyAction &a : Gui::keyActions()) {
        const QString name = QString::fromLatin1(a.name);
        const QString def = Gui::defaultBinding(m_cfg.profile(), name);
        auto *edit = new QLineEdit(m_cfg.binding(name));
        edit->setPlaceholderText(def);
        connect(edit, &QLineEdit::textChanged, this, [=](const QString &text) {
            const bool valid = text.trimmed().isEmpty() || Gui::isValidBinding(text);
            edit->setStyleSheet(valid ? QString() : QStringLiteral("color: #c5221f;"));
            edit->setToolTip(valid ? QString() : QStringLiteral("Неверный формат (пример: ctrl+alt+right, exec:notify-send hi)"));
            if (!valid) return; // 正しくなるまで保存しない
            m_cfg.setBinding(name, text);
            scheduleSave();
        });
        m_resetters[QStringLiteral("Key.") + name] = [=] { edit->setText(def); };
        g->addWidget(new QLabel(Gui::actionLabel(a.id)), row, 0);
        g->addWidget(edit, row, 1);
        row++;
    }
    p->addWidget(card(QStringLiteral("Назначение клавиш"),
                      QStringLiteral("Доступные клавиши: ctrl alt shift super, a-z, 0-9, f1-f12, left right up down, tab escape return space,"
                                     "pageup pagedown home end、playpause back forward"), g));
    p->addStretch(1);
}

// ---- ランチャー ----

void SettingsWindow::launcherPage()
{
    QVBoxLayout *p = newPage(QStringLiteral("Лаунчер"), QStringLiteral("Лаунчер"),
                             QStringLiteral("Свайп четырьмя пальцами вверх открывает список в центре экрана. Выберите мышью или начните печатать для фильтра,"
                                            "Запуск стрелками и Enter. Направление свайпа меняется на странице жестов."));

    auto *browser = new QVBoxLayout;
    const Gui::LauncherItem found = defaultBrowserItem();
    auto *check = new QCheckBox(!found.target.isEmpty() ? QStringLiteral("Браузер по умолчанию (") + found.name + QStringLiteral(") показывать первым")
                                                        : QStringLiteral("Показывать браузер по умолчанию первым"));
    check->setChecked(m_showBrowser);
    connect(check, &QCheckBox::toggled, this, [this](bool on) {
        m_showBrowser = on;
        saveLauncher();
    });
    m_resetters[QStringLiteral("LauncherBrowser")] = [check] { check->setChecked(true); };
    browser->addWidget(check);
    browser->addWidget(textLabel(!found.target.isEmpty()
                                     ? QStringLiteral("Показывается первым, отдельно от добавленных. Меняется вместе с системным браузером по умолчанию.")
                                     : QStringLiteral("Браузер по умолчанию не найден (задаётся в настройках системы, «Приложения по умолчанию»)."), true));
    auto *tryIt = new QPushButton(QStringLiteral("Открыть лаунчер"));
    connect(tryIt, &QPushButton::clicked, this, [this] { emit launcherRequested(); });
    browser->addWidget(tryIt, 0, Qt::AlignLeft);
    p->addWidget(card(QStringLiteral("Браузер по умолчанию"), QString(), browser));

    auto *items = new QVBoxLayout;
    items->addWidget(launcherEditor());
    p->addWidget(card(QStringLiteral("Элементы"), QStringLiteral("Идут после браузера по умолчанию, сверху вниз. Имя и цель меняются в полях ниже."), items));
    p->addStretch(1);
}

void SettingsWindow::saveLauncher()
{
    if (!Gui::saveLauncherItems(Gui::launcherConfPath(), m_items, m_showBrowser)) {
        m_footer->setText(QStringLiteral("Не удалось сохранить настройки лаунчера."));
    }
}

void SettingsWindow::refreshLauncherList(int select)
{
    m_loading = true;
    m_launchList->clear();
    for (const Gui::LauncherItem &it : m_items) {
        auto *w = new QListWidgetItem(launcherIcon(it), (it.name.isEmpty() ? QStringLiteral("(без имени)") : it.name) + QLatin1Char('\n') + it.target);
        m_launchList->addItem(w);
    }
    m_launchList->setCurrentRow(qMin(select, m_items.size() - 1));
    m_loading = false;
    showLauncherDetail();
}

void SettingsWindow::showLauncherDetail()
{
    const int i = m_launchList->currentRow();
    const bool has = i >= 0 && i < m_items.size();
    m_nameEdit->setText(has ? m_items[i].name : QString());
    m_targetEdit->setText(has ? m_items[i].target : QString());
    m_nameEdit->setEnabled(has);
    m_targetEdit->setEnabled(has);
}

void SettingsWindow::addLauncherItem(const QString &kind, const QString &target)
{
    Gui::LauncherItem it;
    it.kind = kind;
    it.target = target;
    it.name = Gui::defaultItemName(kind, target);
    m_items << it;
    saveLauncher();
    refreshLauncherList(m_items.size() - 1);
}

QWidget *SettingsWindow::launcherEditor()
{
    auto *w = new QWidget;
    auto *editor = new QVBoxLayout(w);
    editor->setContentsMargins(0, 0, 0, 0);

    m_launchList = new QListWidget;
    m_launchList->setIconSize(QSize(32, 32));
    m_launchList->setMinimumHeight(200);
    editor->addWidget(m_launchList);

    auto *add = new QHBoxLayout;
    auto *order = new QHBoxLayout;
    auto button = [](QHBoxLayout *row, const QString &text) {
        auto *b = new QPushButton(text);
        row->addWidget(b);
        return b;
    };
    QPushButton *addApp = button(add, QStringLiteral("Добавить приложение…"));
    QPushButton *addFolder = button(add, QStringLiteral("Добавить папку…"));
    QPushButton *addUrl = button(add, QStringLiteral("Добавить URL…"));
    QPushButton *addCommand = button(add, QStringLiteral("Добавить команду…"));
    add->addStretch(1);
    QPushButton *up = button(order, QStringLiteral("↑ Вверх"));
    QPushButton *down = button(order, QStringLiteral("↓ Вниз"));
    QPushButton *del = button(order, QStringLiteral("Удалить"));
    order->addStretch(1);
    editor->addLayout(add);
    editor->addLayout(order);

    auto *detail = new QGridLayout;
    m_nameEdit = new QLineEdit;
    m_targetEdit = new QLineEdit;
    detail->addWidget(new QLabel(QStringLiteral("Имя")), 0, 0);
    detail->addWidget(m_nameEdit, 0, 1);
    detail->addWidget(new QLabel(QStringLiteral("Цель")), 1, 0);
    detail->addWidget(m_targetEdit, 1, 1);
    detail->setColumnStretch(1, 1);
    editor->addLayout(detail);

    auto updateRow = [this](int i) {
        QListWidgetItem *w = m_launchList->item(i);
        if (!w) return;
        w->setText((m_items[i].name.isEmpty() ? QStringLiteral("(без имени)") : m_items[i].name) + QLatin1Char('\n') + m_items[i].target);
        w->setIcon(launcherIcon(m_items[i]));
    };
    connect(m_launchList, &QListWidget::currentRowChanged, this, [this] {
        if (!m_loading) showLauncherDetail();
    });
    connect(m_nameEdit, &QLineEdit::textEdited, this, [this, updateRow](const QString &t) {
        const int i = m_launchList->currentRow();
        if (i < 0 || i >= m_items.size()) return;
        m_items[i].name = t;
        updateRow(i);
        saveLauncher();
    });
    connect(m_targetEdit, &QLineEdit::textEdited, this, [this, updateRow](const QString &t) {
        const int i = m_launchList->currentRow();
        const QString target = t.trimmed();
        if (i < 0 || i >= m_items.size() || target.isEmpty()) return; // 空のままでは保存しない
        m_items[i].target = target;
        updateRow(i);
        saveLauncher();
    });

    connect(addApp, &QPushButton::clicked, this, [this] {
        const QStringList files = QFileDialog::getOpenFileNames(this, QStringLiteral("Приложения в лаунчере"),
                                                                QStringLiteral("/usr/share/applications"),
                                                                QStringLiteral("Приложения (*.desktop);;Все файлы (*)"));
        for (const QString &f : files) addLauncherItem(QStringLiteral("app"), f);
    });
    connect(addFolder, &QPushButton::clicked, this, [this] {
        const QString d = QFileDialog::getExistingDirectory(this, QStringLiteral("Папки в лаунчере"));
        if (!d.isEmpty()) addLauncherItem(QStringLiteral("folder"), d);
    });
    connect(addUrl, &QPushButton::clicked, this, [this] {
        QString u = QInputDialog::getText(this, QStringLiteral("Добавить URL"), QStringLiteral("URL")).trimmed();
        if (u.isEmpty()) return;
        if (!Gui::looksLikeUrl(u) && u.contains(QLatin1Char('.')) && !u.contains(QLatin1Char(' '))) u = QStringLiteral("https://") + u;
        if (!Gui::looksLikeUrl(u)) {
            QMessageBox::warning(this, QStringLiteral("Настройки MAGITRA"), QStringLiteral("Введите URL, начинающийся с https://"));
            return;
        }
        addLauncherItem(QStringLiteral("url"), u);
    });
    connect(addCommand, &QPushButton::clicked, this, [this] {
        const QString c = QInputDialog::getText(this, QStringLiteral("Добавить команду"), QStringLiteral("Команда")).trimmed();
        if (!c.isEmpty()) addLauncherItem(QStringLiteral("command"), c);
    });
    connect(up, &QPushButton::clicked, this, [this] {
        const int i = m_launchList->currentRow();
        if (i <= 0 || i >= m_items.size()) return;
        m_items.swapItemsAt(i, i - 1);
        saveLauncher();
        refreshLauncherList(i - 1);
    });
    connect(down, &QPushButton::clicked, this, [this] {
        const int i = m_launchList->currentRow();
        if (i < 0 || i >= m_items.size() - 1) return;
        m_items.swapItemsAt(i, i + 1);
        saveLauncher();
        refreshLauncherList(i + 1);
    });
    connect(del, &QPushButton::clicked, this, [this] {
        const int i = m_launchList->currentRow();
        if (i < 0 || i >= m_items.size()) return;
        m_items.removeAt(i);
        saveLauncher();
        refreshLauncherList(i);
    });

    refreshLauncherList(0);
    return w;
}

// ---- 全般 ----

void SettingsWindow::generalPage()
{
    QVBoxLayout *p = newPage(QStringLiteral("Общие"), QStringLiteral("Общие"), QString());

    auto *agent = new QVBoxLayout;
    m_agentStatus = new QLabel;
    QFont f = m_agentStatus->font();
    f.setBold(true);
    m_agentStatus->setFont(f);
    agent->addWidget(m_agentStatus);
    p->addWidget(card(QStringLiteral("Фоновая программа"), QStringLiteral("Служба (magitrad), которая принимает ввод с трекпада и управляет указателем."), agent));

    auto *reset = new QVBoxLayout;
    auto *resetAllButton = new QPushButton(QStringLiteral("Сбросить все настройки"));
    reset->addWidget(resetAllButton, 0, Qt::AlignLeft);
    connect(resetAllButton, &QPushButton::clicked, this, [this] { resetAll(); });
    p->addWidget(card(QStringLiteral("Сброс"), QString(), reset));
    p->addStretch(1);
}

void SettingsWindow::updateAgentStatus()
{
    m_agentStatus->setText(m_client.status().running ? QStringLiteral("● Работает") : QStringLiteral("○ Остановлено"));
}

// ---- 保存 ----

void SettingsWindow::scheduleSave()
{
    m_saveTimer.start();
}

void SettingsWindow::saveNow()
{
    if (m_cfg.save(Gui::agentConfPath())) {
        m_footer->setText(QString::fromUtf8(kFooterText));
        m_client.sendConfig();
    } else {
        m_footer->setText(QStringLiteral("Не удалось сохранить настройки."));
    }
}

void SettingsWindow::resetAll()
{
    if (QMessageBox::question(this, QStringLiteral("Настройки MAGITRA"),
                              QStringLiteral("Сбросить все настройки указателя, кликов, вибрации и жестов?"),
                              QMessageBox::Ok | QMessageBox::Cancel) != QMessageBox::Ok) {
        return;
    }
    for (auto it = m_resetters.constBegin(); it != m_resetters.constEnd(); ++it) it.value()();
    m_cfg.resetAll(); // 画面を戻したときに書き込まれた既定値も消す
    scheduleSave();
    m_footer->setText(QStringLiteral("Все настройки сброшены к значениям по умолчанию."));
}
