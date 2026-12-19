// Drives the real S21Aircon / S21Link / Codec code against tools/s21sim.py over a
// pseudo-terminal. Used by test_sim.py; not part of the firmware.
//
//   harness <fd> op...
//     poll[:N]          run N poll cycles (default 1)
//     send:k=v,...      call send() directly: power mode setpoint fan swingV swingH powerful econo
//     print             print the decoded state as one JSON line
//     sync              print SYNC and wait for a line on stdin (the test changes the simulator)
//     checksum:<hex>    print the firmware checksum of the given bytes
//     listen            from now on print PUBLISHED <setpoint> whenever the backend publishes

#include <cstdio>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

#define private public // test access to poll()/send()/state_
#include "ac/S21Aircon.h"
#undef private

using namespace daibee;

extern int g_uart_fd;

static bool parseBool(const std::string &v)
{
    if (v == "1" || v == "true" || v == "on") return true;
    if (v == "0" || v == "false" || v == "off") return false;
    fprintf(stderr, "bad bool %s\n", v.c_str());
    exit(2);
}

static AcMode parseMode(const std::string &v)
{
    for (AcMode m : {AcMode::Auto, AcMode::Dry, AcMode::Cool, AcMode::Heat, AcMode::Fan})
        if (v == toString(m)) return m;
    fprintf(stderr, "bad mode %s\n", v.c_str());
    exit(2);
}

static AcFan parseFan(const std::string &v)
{
    for (AcFan f : {AcFan::Auto, AcFan::Quiet, AcFan::Speed1, AcFan::Speed2, AcFan::Speed3, AcFan::Speed4,
                    AcFan::Speed5})
        if (v == toString(f)) return f;
    fprintf(stderr, "bad fan %s\n", v.c_str());
    exit(2);
}

static std::string opt(const std::optional<int16_t> &v) { return v ? std::to_string(*v) : "null"; }
static const char *jb(bool v) { return v ? "true" : "false"; }

static void printState(const S21Aircon &ac)
{
    const AcState &s = ac.state_;
    printf("{\"online\":%s,\"power\":%s,\"mode\":\"%s\",\"setpoint\":%d,\"fan\":\"%s\",\"swingV\":%s,"
           "\"swingH\":%s,\"powerful\":%s,\"econo\":%s,\"room\":%s,\"outdoor\":%s,\"coil\":%s,"
           "\"compressorOn\":%s,\"hz\":%u,\"supportedRH\":%s,\"supportedRa\":%s}\n",
           jb(s.online), jb(s.power), toString(s.mode), s.setpoint, toString(s.fan), jb(s.swingV), jb(s.swingH),
           jb(s.powerful), jb(s.econo), opt(s.roomTemp).c_str(), opt(s.outdoorTemp).c_str(),
           opt(s.coilTemp).c_str(), jb(s.compressorOn), static_cast<unsigned>(s.compressorHz),
           jb(ac.supported('R', 'H')), jb(ac.supported('R', 'a')));
    fflush(stdout);
}

static AcCommand parseCommand(const std::string &spec)
{
    AcCommand cmd;
    size_t    pos = 0;
    while (pos < spec.size()) {
        size_t      end  = spec.find(',', pos);
        std::string item = spec.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
        pos              = end == std::string::npos ? spec.size() : end + 1;
        size_t eq        = item.find('=');
        if (eq == std::string::npos) {
            fprintf(stderr, "bad send item %s\n", item.c_str());
            exit(2);
        }
        std::string k = item.substr(0, eq), v = item.substr(eq + 1);
        if (k == "power") cmd.power = parseBool(v);
        else if (k == "mode") cmd.mode = parseMode(v);
        else if (k == "setpoint") cmd.setpoint = static_cast<int16_t>(std::stoi(v));
        else if (k == "fan") cmd.fan = parseFan(v);
        else if (k == "swingV") cmd.swingV = parseBool(v);
        else if (k == "swingH") cmd.swingH = parseBool(v);
        else if (k == "powerful") cmd.powerful = parseBool(v);
        else if (k == "econo") cmd.econo = parseBool(v);
        else {
            fprintf(stderr, "bad send key %s\n", k.c_str());
            exit(2);
        }
    }
    return cmd;
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: harness <fd> op...\n");
        return 2;
    }
    g_uart_fd = atoi(argv[1]);

    S21Aircon ac(S21Link::Config{UART_NUM_1, 10, 11, false});
    if (!ac.link_.init(ac.cfg_)) {
        fprintf(stderr, "link init failed\n");
        return 1;
    }

    for (int i = 2; i < argc; ++i) {
        std::string op = argv[i];
        if (op == "poll" || op.rfind("poll:", 0) == 0) {
            int n = op == "poll" ? 1 : std::stoi(op.substr(5));
            for (int k = 0; k < n; ++k) ac.poll();
        } else if (op.rfind("send:", 0) == 0) {
            ac.send(parseCommand(op.substr(5)));
        } else if (op == "listen") {
            ac.listener_ = [](const AcState &st) {
                printf("PUBLISHED %d\n", st.setpoint);
                fflush(stdout);
            };
        } else if (op == "print") {
            printState(ac);
        } else if (op == "sync") {
            printf("SYNC\n");
            fflush(stdout);
            std::string line;
            if (!std::getline(std::cin, line)) return 1;
        } else if (op.rfind("checksum:", 0) == 0) {
            std::string          hex = op.substr(9);
            std::vector<uint8_t> bytes;
            for (size_t j = 0; j + 1 < hex.size(); j += 2) bytes.push_back(std::stoi(hex.substr(j, 2), nullptr, 16));
            printf("CHECKSUM %02X\n", s21::checksum(bytes.data(), bytes.size()));
            fflush(stdout);
        } else {
            fprintf(stderr, "unknown op %s\n", op.c_str());
            return 2;
        }
    }
    return 0;
}
