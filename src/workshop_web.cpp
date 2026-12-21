// Separate Qt process: the launcher stays usable if the web engine is unavailable.
#include "workshop.hpp"
#include <QApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTimer>
#include <QWebEngineNewWindowRequest>
#include <QWebEnginePage>
#include <QWebEngineProfile>
#include <QWebEngineScript>
#include <QWebEngineSettings>
#include <QWebEngineView>
#include <QWindow>
#include <cstdio>
#include <memory>
#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

static const QUrl home("https://steamcommunity.com/workshop/browse/?appid=4000");
static bool allowed(const QUrl& url) {
    return url.scheme() == "https" && url.host() == "steamcommunity.com" &&
           url.userInfo().isEmpty() && url.port(443) == 443;
}

class WorkshopPage : public QWebEnginePage {
public:
    using QWebEnginePage::QWebEnginePage;
    bool acceptNavigationRequest(const QUrl& url, NavigationType, bool main) override {
        return !main || allowed(url);
    }
};

// Read geometry from the launcher. Closing its pipe also closes this process.
static void syncWindow(QWidget& widget) {
    static QByteArray pending;
    char data[1024];
#ifdef _WIN32
    DWORD available = 0, count = 0;
    HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
    if (!PeekNamedPipe(input, nullptr, 0, nullptr, &available, nullptr)) return QApplication::quit();
    if (!available) return;
    if (!ReadFile(input, data, sizeof(data), &count, nullptr)) return QApplication::quit();
#else
    auto count = read(STDIN_FILENO, data, sizeof(data));
    if (count < 0 && (errno == EAGAIN || errno == EINTR)) return;
#endif
    if (count <= 0) return QApplication::quit();
    pending.append(data, count);
    while (pending.contains('\n')) {
        auto end = pending.indexOf('\n');
        auto line = pending.left(end);
        pending.remove(0, end + 1);
        int x, y, w, h;
        if (std::sscanf(line.constData(), "%d %d %d %d", &x, &y, &w, &h) != 4) continue;
        if (w <= 0 || h <= 0) widget.hide();
        else {
            auto scale = widget.devicePixelRatioF();
            widget.setGeometry(qRound(x / scale), qRound(y / scale), qRound(w / scale), qRound(h / scale));
            widget.show();
        }
    }
}

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    const auto parentId = QString::fromLatin1(argv[1]).toULongLong();
    if (!parentId) return 2;
#ifndef _WIN32
    fcntl(STDIN_FILENO, F_SETFL, O_NONBLOCK);
    qputenv("QT_QPA_PLATFORM", "xcb");
#ifdef PGL_QT_PLUGINS
    qputenv("QT_PLUGIN_PATH", PGL_QT_PLUGINS);
    qputenv("QTWEBENGINEPROCESS_PATH", PGL_ENGINE "/libexec/QtWebEngineProcess");
    qputenv("QTWEBENGINE_RESOURCES_PATH", PGL_ENGINE "/resources");
    qputenv("QTWEBENGINE_LOCALES_PATH", PGL_ENGINE "/qtwebengine_locales");
#endif
#endif
    QApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
    QApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    std::unique_ptr<QWindow> parent(QWindow::fromWinId(WId(parentId)));
    if (!parent) return 3;
    QWebEngineProfile profile; // Ephemeral session, no saved cookies.
    QWidget panel(nullptr, Qt::FramelessWindowHint);
    panel.winId();
    panel.windowHandle()->setParent(parent.get());
    panel.setStyleSheet("QWidget{background:#121820;color:#eef3fc;font-size:14px;}"
                        "QPushButton,QLineEdit{padding:7px;border-radius:4px;background:#243044;}"
                        "QPushButton:hover{background:#354867;} QPushButton:disabled{color:#8593a5;}");
    QVBoxLayout layout(&panel);
    layout.setContentsMargins(0,0,0,0);
    QHBoxLayout bar;
    layout.addLayout(&bar);
    QPushButton back("Back"), forward("Next"), browse("GMod"), reload("Reload"), install("Install with PGL");
    QLineEdit address;
    address.setReadOnly(true);
    bar.addWidget(&back); bar.addWidget(&forward); bar.addWidget(&browse);
    bar.addWidget(&reload); bar.addWidget(&address, 1); bar.addWidget(&install);
    install.setStyleSheet("QPushButton:enabled{background:#246ad5;font-weight:bold;}");
    install.setEnabled(false);
    QWebEngineView view;
    auto* page = new WorkshopPage(&profile, &view);
    view.setPage(page);
    view.setContextMenuPolicy(Qt::NoContextMenu);
    layout.addWidget(&view, 1);
    QObject::connect(&back, &QPushButton::clicked, &view, &QWebEngineView::back);
    QObject::connect(&forward, &QPushButton::clicked, &view, &QWebEngineView::forward);
    QObject::connect(&reload, &QPushButton::clicked, &view, &QWebEngineView::reload);
    QObject::connect(&browse, &QPushButton::clicked, &view, [&]{ view.load(home); });
    QObject::connect(page, &QWebEnginePage::newWindowRequested, &view, [&](QWebEngineNewWindowRequest& r){
        if (r.isUserInitiated() && allowed(r.requestedUrl())) view.load(r.requestedUrl());
    });
    auto currentId = [&] { return gmod::workshop::item_id(view.url().toEncoded().toStdString()); };
    auto request = [&] {
        auto id = currentId();
        if (id.empty() || !panel.isVisible() || !install.isEnabled()) return;
        std::printf("INSTALL %s\n", id.c_str());
        std::fflush(stdout);
    };
    QObject::connect(&install, &QPushButton::clicked, &view, request);
    QObject::connect(&view, &QWebEngineView::urlChanged, &view, [&](const QUrl& url) {
        address.setText(url.toDisplayString());
        install.setEnabled(!currentId().empty() && !page->isLoading());
    });
    QObject::connect(&view, &QWebEngineView::loadStarted, &view, [&]{ install.setEnabled(false); });
    QObject::connect(&view, &QWebEngineView::loadFinished, &view, [&](bool ok) {
        install.setEnabled(ok && !currentId().empty());
        if (!ok) address.setText("Page unavailable. Check your connection and click Reload.");
    });

    // A separate button beside Subscribe. Do not modify Steam's subscription state.
    QTimer timer;
    unsigned tick = 0;
    QObject::connect(&timer, &QTimer::timeout, &panel, [&] {
        syncWindow(panel);
        if (++tick % 12 || !panel.isVisible() || !install.isEnabled()) return;
        auto id = currentId();
        page->runJavaScript(R"js((() => {
            const anchor = document.querySelector('#SubscribeItemBtn, .subscribe_button, .workshopItemTitle');
            if (anchor && !document.getElementById('pgl-install')) {
                const b = document.createElement('button');
                b.id='pgl-install'; b.type='button'; b.textContent='Install with PGL';
                b.style.cssText='background:#246ad5;color:white;font:bold 15px sans-serif;padding:10px 18px;border:0;border-radius:4px;cursor:pointer;margin:8px';
                b.addEventListener('click', e => { if (e.isTrusted) window.pglInstall = location.href; });
                anchor.after(b);
            }
            const clicked = window.pglInstall === location.href;
            window.pglInstall = null;
            return clicked;
        })())js", QWebEngineScript::ApplicationWorld, [&, id](const QVariant& clicked) {
            if (clicked.toBool() && currentId() == id) request();
        });
    });
    timer.start(25);
    view.load(home);
    return app.exec();
}
