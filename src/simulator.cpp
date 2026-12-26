// The web app without the game: same server, plus POST /api/sim for game events.
// Usage: workout-vi-sim [data directory]

#include "service.hpp"

#include <iostream>

int main(int argc, char** argv)
{
    try {
        wvi::Service service(argc > 1 ? argv[1] : "workout-vi", true,
                             [](const std::string& line) { std::cout << line << std::endl; });
        service.app().set_mode("simulator");
        std::cout << "Beenden mit Strg+C" << std::endl;
        for (;;)
            std::this_thread::sleep_for(std::chrono::hours(1));
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
