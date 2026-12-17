// Reproduces Cardinal's set-up on the MPC backend: a hidden window in its own Application is made
// first (Cardinal loads graphics through it), then the real window is shown and must reach the
// display. Draws a red square on white; run under a display and check the screen (see run_x.sh).
#include "Application.hpp"
#include "NanoVG.hpp"
#include "Window.hpp"

#include <cstdio>
#include <unistd.h>

USE_NAMESPACE_DGL;

struct Drawing : NanoTopLevelWidget {
    explicit Drawing(Window& w) : NanoTopLevelWidget(w) {}
    void onNanoDisplay() override
    {
        beginPath();
        rect(0, 0, getWidth(), getHeight());
        fillColor(255, 255, 255);
        fill();
        beginPath();
        rect(100, 100, 200, 200);
        fillColor(220, 20, 30);
        fill();
        repaint();
    }
};

int main()
{
    Application hiddenApp(false);
    Window hiddenWindow(hiddenApp, 0, 640, 480, 0.0, true);
    hiddenApp.idle();
    {
        const Window::ScopedGraphicsContext sgc(hiddenWindow);
        std::printf("hidden window context ok\n");
    }

    Application app(true);
    Window window(app);
    Drawing drawing(window);
    window.setResizable(true);
    window.setSize(640, 480);
    window.show();

    for (int i = 0; i < 120 && !app.isQuitting(); ++i)
    {
        app.idle();
        hiddenApp.idle();
        usleep(16000);
    }

    std::printf("done\n");
    return 0;
}
