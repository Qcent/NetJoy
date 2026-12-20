/*

Copyright (c) 2026 Dave Quinn <qcent@yahoo.com>

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.

*/

#include "ArgumentParser.hpp"
#include "NetworkCommunication.h"
#include "FPSCounter.hpp"
#include "JoyReceiver++.h"

static void overwriteFPS(const std::string& text) {
    // Move the cursor to the beginning of the last line
    std::cout << "\033[F";
    // Write the new text
    std::cout << text + "  " << std::endl;
}
static void overwriteLatency(const std::string& text) {
    repositionConsoleCursor(-1, 27);
    std::cout << text << std::endl;
}


int main(int argc, char* argv[]) {
    JOYRECEIVER_INIT_VARIABLES();
    
    // Set Version into window title
    wchar_t winTitle[30] = { 0 };
    wcscpy_s(winTitle, L"JoyReceiver++ ");
    wcscat_s(winTitle, APP_VERSION_NUM);
    wcscat_s(winTitle, args.udp ? L" UPD" : L" TCP");
    SetConsoleTitleW(winTitle);

    // Get the console input handle to disable Quick Edit Mode
    HANDLE console = GetStdHandle(STD_INPUT_HANDLE);
    DWORD inMode = 0, outMode = 0;
    DetermineConsoleMode(inMode, outMode);
    SetConsoleMode(console, inMode & ~ENABLE_QUICK_EDIT_MODE);

    // Macro for shared functions: do_fps_counting() and do_latency_timing()
    CONSOLE_FPS_N_LATENCY_FUNCTIONS();

    // Register the signal handler
    std::signal(SIGINT, signalHandler);

    JOYRECEIVER_INIT_VIGEM_BUS();
    JOYRECEIVER_DETERMINE_IPS_START_SERVER();

    // Set Up Console
    hideConsoleCursor();
    clearConsoleScreen();
    ///********************************
    // Make Connection -> Receive Input Loop
    while (!APP_KILLED) {
        std::cout << "Waiting for Connection on port : " << args.port << (args.udp ? " UDP" : " TCP")
            << "\n\t\t LAN : ";
        // output multiple LAN ips
        for (size_t i = 0; i < localIPs.size(); ++i) {
            if (i > 0) std::cout << ", ";
            std::cout << localIPs[i];
        }
            
        std::cout << "\n\t\t WAN : " << externalIP << std::endl;

        // Await Connection in Non Blocking Mode
        JOYRECEIVER_CONSOLE_AWAIT_CONNECTION();

        if (APP_KILLED) break;

        // Receive Operating Mode and Client Timing
        bytesReceived = server.receive_data(buffer, buffer_size);
        if (bytesReceived < 1) {
            std::cout << "<< Connection (" << connectionIP << ") Failed >> " << std::endl;
            break;
        }
        
        JOYRECEIVER_GET_MODE_AND_TIMING_FROM_BUFFER(buffer, bytesReceived, client_timing, op_mode, fps_report_frames);
        if (op_mode == -1) break;
        std::cout << "<< Connection (" << connectionIP << ") Received >> \r\n";
        std::cout << "  Emulating " << ((op_mode == 2) ? "DS4" : "XBOX") << " Controller @ " << client_timing << "fps" << std::endl;
        JOYRECEIVER_PLUGIN_VIGEM_CONTROLLER();

        // Send response back to client
        allGood = server.send_data("Go for Joy!", 12);
        if (allGood < 1) {
            std::cout << "<< Connection (" << connectionIP << ") Failed >>" << std::endl;
            break;
        }
        
        // Prep UI for loop
        std::cout << std::endl << std::endl;
        fps_counter.reset();
        latencyTimer.reset();
        buffer_size = ((op_mode == 2) ? DS4_REPORT_NETWORK_DATA_SIZE : XBOX_REPORT_NETWORK_DATA_SIZE);
        const int rx_size = UDP_COMMUNICATION ? (std::max)(buffer_size, (int)sizeof(UDPConnection::SIGPacket)) : buffer_size;

        memset(feedBackComp, 0, sizeof(feedBackComp));
        memset(feedbackData, 0, sizeof(feedbackData));

        /* Start Receive Joystick Data Loop */
        while (!APP_KILLED) {
            //*****************************
            // Receive joystick input from client to the buffer
            receive:
            bytesReceived = server.receive_data(buffer, rx_size);
            if (bytesReceived < 1) {
                break;
            }
            if (bytesReceived == (int)sizeof(UDPConnection::SIGPacket)) {
                JOYRECEIVER_PROCESS_SIGNAL_PACKET();
            }
            if (bytesReceived != buffer_size) {
                JOYRECEIVER_GET_COMPLETE_PACKET();
            }

            if (UDP_COMMUNICATION) {
                // If newer input datagrams are already queued (burst, or we briefly
                // fell behind), skip straight to the newest complete report instead
                // of replaying stale ones and adding latency. Non-report packets
                // (signals) are left for the next loop iteration.
                while (server.get_available_data_size() == buffer_size) {
                    int nextBytes = server.receive_data(buffer, rx_size);
                    if (nextBytes != buffer_size) break;
                    bytesReceived = nextBytes;
                    ++reportsSkipped;
                }
            }

            //******************************
            // Update virtual gamepad
            if (op_mode == 2) {
                // Cast the buffer to an DS4_REPORT_EX pointer
                ds4_report_ex = *reinterpret_cast<DS4_REPORT_EX*>(buffer);
                vigem_target_ds4_update_ex(vigemClient, gamepad, ds4_report_ex);
#if DEVTEST
                output_extra_ds4_data(ds4_report_ex);
#endif
            }
            else {
                // Cast the buffer to an XUSB_REPORT pointer
                xbox_report = *reinterpret_cast<XUSB_REPORT*>(buffer);
                vigem_target_x360_update(vigemClient, gamepad, xbox_report);
            }

            //*******************************
            // Send response back to client :: Rumble + lightbar data
            {
                static int frameCount = 0;
                lock.lock();
                // gives at least 5 feedback responses a second to avoid timeouts
                if (std::memcmp(feedBackComp, feedbackData, sizeof(feedbackData)) != 0 || (frameCount += 5) > client_timing) {
                    std::memcpy(feedBackComp, feedbackData, sizeof(feedbackData));
                    frameCount = 0;

                    allGood = server.send_data(feedbackData, sizeof(feedbackData));
                    if (allGood < 1) {
                        break;
                    }
                }
                lock.unlock();
            }

            // FPS output
            if (args.latency) {
                fpsOutput = do_fps_counting(fps_report_frames);
                if (!fpsOutput.empty()) {
                    overwriteFPS("FPS: " + fpsOutput);
                }
                latencyOutput = do_latency_timing();
                if (latencyOutput > 0.0) {
                    double latencyMs = max(0.0, (latencyOutput - (1.0 / client_timing)) * 500.0);
                    sprintf(latencyBuffer, "Latency: %.5f ms ", latencyMs);
                    overwriteLatency(latencyBuffer);
                }
            }
        }
        /* End of Receive Joystick Data Loop */
        
        if (!APP_KILLED) {
            clearConsoleScreen();
            std::cout << "<< Connection (" << connectionIP << ") Lost >>" << std::endl;
        }

        // Unregister rumble notifications // unplug virtual deveice
        JOYRECEIVER_UNPLUG_VIGEM_CONTROLLER();
    }
    if (UDP_COMMUNICATION) server.hang_up();
    JOYRECEIVER_SHUTDOWN_VIGEM_BUS();
    RestoreConsoleMode();
    swallowInput();
    showConsoleCursor();
    
    return 1;
}

void signalHandler(int signal) {
    if (signal == SIGINT) {
        std::cout << "\r\n<< Exiting >>" << std::endl;
        APP_KILLED = 1;
        Sleep(5);
    }
}