#ifndef FEATHEROS_TESTS_VT_SESSIONS_H
#define FEATHEROS_TESTS_VT_SESSIONS_H

#include <string>

// Bytes recorded from the serial line of the SHELL smoke test on x86-64, which the console receives
// too: the shell's line editing, two vi sessions and top.
namespace VtSessions
{

inline std::string Shell()
{
    return
        "/home> eco edited line\r/home> eco edited line\033[J\033[8G\r/home> eco edited line\033"
        "[J\033[9G\r/home> eco edited line\033[J\033[10G\r/home> echo edited line\033[J\033[1"
        "1G\r/home> echo edited line\033[J\033[24G\r\n"
        "edited line\r\n"
        "/home> \r/home> echo edited line\033[J\033[24G\r\n"
        "edited line\r\n"
        "/home> echo wrong\r/home> \033[J\033[8Gecho right words\r/home> echo right \033[J\033"
        "[19G\r/home> echo \033[J\033[13Gafter-kill\r\n"
        "after-kill\r\n"
        "/home> echo deleteXX\r/home> echo deleteXX\033[J\033[20G\r/home> echo deleteXX\033[J"
        "\033[19G\r/home> echo deleteX\033[J\033[19G\r/home> echo delete\033[J\033[19G done\r"
        "\n"
        "delete done\r\n"
        "/home> echo esc ok\r\n"
        "esc ok\r\n"
        "//home> eco edited in script | upper\033[J\033[8G\r/home> eco edited in script | upp"
        "er\033[J\033[9G\r/home> eco edited in script | upper\033[J\033[10G\r/home> echo edit"
        "ed in script | upper\033[J\033[11G\r/home> echo edited in script | upper\033[J\033[3"
        "7G\r\n";
}

inline std::string Vi()
{
    return
        "/tmp> vi vi.txt\r\n"
        "\033[\0771049h\033[\07725l\033[1;1Hhello world\033[K\033[2;1Hsecond line\033[K\033[3"
        ";1HThird line\033[K\033[4;1H~\033[K\033[5;1H~\033[K\033[6;1H~\033[K\033[7;1H~\033[K\033"
        "[8;1H~\033[K\033[9;1H~\033[K\033[10;1H~\033[K\033[11;1H~\033[K\033[12;1H~\033[K\033["
        "13;1H~\033[K\033[14;1H~\033[K\033[15;1H~\033[K\033[16;1H~\033[K\033[17;1H~\033[K\033"
        "[18;1H~\033[K\033[19;1H~\033[K\033[20;1H~\033[K\033[21;1H~\033[K\033[22;1H~\033[K\033"
        "[23;1H~\033[K\033[24;1H~\033[K\033[25;1H~\033[K\033[26;1H~\033[K\033[27;1H~\033[K\033"
        "[28;1H~\033[K\033[29;1H~\033[K\033[30;1H~\033[K\033[31;1H~\033[K\033[32;1H~\033[K\033"
        "[33;1H~\033[K\033[34;1H~\033[K\033[35;1H~\033[K\033[36;1H~\033[K\033[37;1H~\033[K\033"
        "[38;1H~\033[K\033[39;1H~\033[K\033[40;1H~\033[K\033[41;1H~\033[K\033[42;1H~\033[K\033"
        "[43;1H~\033[K\033[44;1H~\033[K\033[45;1H\"vi.txt\" 3L, 35B                          "
        "                                                                 1,1\033[K\033[1;1H\033"
        "[\07725h\033[\07725l\033[1;1Hello world\033[K\033[1;1H\033[\07725h\033[\07725l\033[4"
        "5;1H:\033[K\033[45;2H\033[\07725h\033[\07725l\033[45;1H:q\033[K\033[45;3H\033[\07725"
        "h\033[\07725l\033[45;1HNo write since last change (add ! to override)               "
        "                                              1,1\033[K\033[1;1H\033[\07725h\033[\077"
        "25l\033[45;1H:\033[K\033[45;2H\033[\07725h\033[\07725l\033[45;1H:q\033[K\033[45;3H\033"
        "[\07725h\033[\07725l\033[45;1H:q!\033[K\033[45;4H\033[\07725h\033[\0771049l/home> vi"
        " /tmp/sv.txt\r\n"
        "\033[\0771049h\033[\07725l\033[1;1H\033[K\033[2;1H~\033[K\033[3;1H~\033[K\033[4;1H~\033"
        "[K\033[5;1H~\033[K\033[6;1H~\033[K\033[7;1H~\033[K\033[8;1H~\033[K\033[9;1H~\033[K\033"
        "[10;1H~\033[K\033[11;1H~\033[K\033[12;1H~\033[K\033[13;1H~\033[K\033[14;1H~\033[K\033"
        "[15;1H~\033[K\033[16;1H~\033[K\033[17;1H~\033[K\033[18;1H~\033[K\033[19;1H~\033[K\033"
        "[20;1H~\033[K\033[21;1H~\033[K\033[22;1H~\033[K\033[23;1H~\033[K\033[24;1H~\033[K\033"
        "[25;1H~\033[K\033[26;1H~\033[K\033[27;1H~\033[K\033[28;1H~\033[K\033[29;1H~\033[K\033"
        "[30;1H~\033[K\033[31;1H~\033[K\033[32;1H~\033[K\033[33;1H~\033[K\033[34;1H~\033[K\033"
        "[35;1H~\033[K\033[36;1H~\033[K\033[37;1H~\033[K\033[38;1H~\033[K\033[39;1H~\033[K\033"
        "[40;1H~\033[K\033[41;1H~\033[K\033[42;1H~\033[K\033[43;1H~\033[K\033[44;1H~\033[K\033"
        "[45;1H\"/tmp/sv.txt\" [New]                                                         "
        "                               1,1\033[K\033[1;1H\033[\07725h\033[\07725l\033[45;1H-"
        "- INSERT --                                                                         "
        "                      1,1\033[K\033[1;1H\033[\07725h\033[\07725l\033[1;1Hv\033[K\033"
        "[45;1H-- INSERT --                                                                  "
        "                             1,2\033[K\033[1;2H\033[\07725h\033[\07725l\033[1;1Hvi\033"
        "[K\033[45;1H-- INSERT --                                                            "
        "                                   1,3\033[K\033[1;3H\033[\07725h\033[\07725l\033[1;"
        "1Hvi \033[K\033[45;1H-- INSERT --                                                   "
        "                                            1,4\033[K\033[1;4H\033[\07725h\033[\0772"
        "5l\033[1;1Hvi i\033[K\033[45;1H-- INSERT --                                         "
        "                                                      1,5\033[K\033[1;5H\033[\07725h"
        "\033[\07725l\033[1;1Hvi in\033[K\033[45;1H-- INSERT --                              "
        "                                                                 1,6\033[K\033[1;6H\033"
        "[\07725h\033[\07725l\033[1;1Hvi in \033[K\033[45;1H-- INSERT --                     "
        "                                                                          1,7\033[K\033"
        "[1;7H\033[\07725h\033[\07725l\033[1;1Hvi in s\033[K\033[45;1H-- INSERT --           "
        "                                                                                    "
        "1,8\033[K\033[1;8H\033[\07725h\033[\07725l\033[1;1Hvi in sc\033[K\033[45;1H-- INSERT"
        " --                                                                                 "
        "              1,9\033[K\033[1;9H\033[\07725h\033[\07725l\033[1;1Hvi in scr\033[K\033"
        "[45;1H-- INSERT --                                                                  "
        "                             1,10\033[K\033[1;10H\033[\07725h\033[\07725l\033[1;1Hvi"
        " in scri\033[K\033[45;1H-- INSERT --                                                "
        "                                               1,11\033[K\033[1;11H\033[\07725h\033["
        "\07725l\033[1;1Hvi in scrip\033[K\033[45;1H-- INSERT --                             "
        "                                                                  1,12\033[K\033[1;1"
        "2H\033[\07725h\033[\07725l\033[1;1Hvi in script\033[K\033[45;1H-- INSERT --         "
        "                                                                                    "
        "  1,13\033[K\033[1;13H\033[\07725h\033[\07725l\033[45;1H                            "
        "                                                                               1,12\033"
        "[K\033[1;12H\033[\07725h\033[\0771049l";
}

inline std::string Top()
{
    return
        "/home> top\r\n"
        "\033[\0771049h\033[\07725l\033[Htop: up 0:02:22, 10 processes, CPU 0.2% of 4; q quit"
        "s\033[K\r\n"
        "  PID S  %CPU CPU     TIME NAME\033[K\r\n"
        "  633 R   1.8   1  0:00.03 top\033[K\r\n"
        "    1 S   0.0   0  0:00.24 init\033[K\r\n"
        "    3 S   0.0   0  0:00.02 dhcp\033[K\r\n"
        "    5 S   0.0   0  0:00.03 shell\033[K\r\n"
        "    6 S   0.0   1  0:00.00 shell\033[K\r\n"
        "    7 S   0.0   0  0:00.01 shell\033[K\r\n"
        "  504 S   0.0   1  0:02.05 shell\033[K\r\n"
        "  624 S   0.0   1  0:00.00 sleep\033[K\r\n"
        "  625 S   0.0   0  0:00.22 script\033[K\r\n"
        "  626 S   0.0   0  0:00.12 shell\033[K\r\n"
        "\033[J\033[\07725h\033[\0771049l[1] Stopped  top\r\n"
        "/home> fg\r\n"
        "top\r\n"
        "\033[\0771049h\033[\07725l\033[Htop: up 0:02:22, 10 processes, CPU 0.2% of 4; q quit"
        "s\033[K\r\n"
        "  PID S  %CPU CPU     TIME NAME\033[K\r\n"
        "  633 R   1.8   1  0:00.03 top\033[K\r\n"
        "    1 S   0.0   0  0:00.24 init\033[K\r\n"
        "    3 S   0.0   0  0:00.02 dhcp\033[K\r\n"
        "    5 S   0.0   0  0:00.03 shell\033[K\r\n"
        "    6 S   0.0   1  0:00.00 shell\033[K\r\n"
        "    7 S   0.0   0  0:00.01 shell\033[K\r\n"
        "  504 S   0.0   1  0:02.05 shell\033[K\r\n"
        "  624 S   0.0   1  0:00.00 sleep\033[K\r\n"
        "  625 S   0.0   0  0:00.22 script\033[K\r\n"
        "  626 S   0.0   0  0:00.12 shell\033[K\r\n"
        "\033[J\033[\07725h\033[\0771049l";
}

} // namespace VtSessions

#endif
