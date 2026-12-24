// The sign-in session (login_core) against a RUNNING Atlas, by hand: never part of the test runs.
//   live_atlas <http base> <http key> <folder>
// Writes the code it would show to <folder>/code, waits up to 60 s for someone to approve it there, renews once, and
// writes the access token to <folder>/access. Prints phases only. Uses curl for the requests.
#include <chrono>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <iostream>
#include <sstream>
#include <thread>

#include "features/login/login_core.h"

using namespace evr::quest::login;

int main(int argc, char** argv) {
    if (argc < 4) return 2;
    const std::string dir = argv[3];
    const PostFn post = [&](const std::string& url, const std::string& bearer, const std::string& body) {
        std::ofstream(dir + "/body", std::ios::binary) << body;
        std::ofstream(dir + "/cfg", std::ios::binary)
            << "url = \"" << url << "\"\nheader = \"Content-Type: application/json\"\n"
            << (bearer.empty() ? "" : "header = \"Authorization: Bearer " + bearer + "\"\n")
            << "data-binary = \"@" << dir << "/body\"\noutput = \"" << dir << "/reply\"\nwrite-out = \"%{http_code}\"\nsilent\n";
        HttpReply r;
        std::FILE* p = popen(("curl -K " + dir + "/cfg").c_str(), "r");
        char status[16] = {};
        if (p && std::fgets(status, sizeof status, p)) r.status = std::atol(status);
        if (p) pclose(p);
        std::ifstream in(dir + "/reply", std::ios::binary);
        std::stringstream s;
        s << in.rdbuf();
        r.body = s.str();
        r.ok = r.status != 0;
        return r;
    };
    Session session;
    session.Start(argv[1], argv[2], Stored(), std::time(nullptr));
    session.WantCode(true);
    bool save = false, renewed = false;
    std::string shown;
    for (const auto end = std::time(nullptr) + 60; std::time(nullptr) < end;) {
        const int wait = session.Step(std::time(nullptr), post, &save);
        std::cout << PhaseName(session.Where()) << (save ? " (saved)" : "") << std::endl;
        const std::string code = session.Code(std::time(nullptr));
        if (!code.empty() && code != shown) std::ofstream(dir + "/code") << (shown = code);
        if (session.Where() == Phase::kSignedIn) {
            if (renewed) {
                std::cout << "account " << session.Account() << std::endl;
                std::ofstream(dir + "/access") << session.Access(std::time(nullptr));
                return 0;
            }
            renewed = true;
            session.DropAccess();
            continue;
        }
        std::this_thread::sleep_for(std::chrono::seconds(wait < 2 ? 1 : 2));
    }
    return 1;
}
