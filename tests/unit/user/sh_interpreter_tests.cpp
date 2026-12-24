#include <catch2/catch_test_macros.hpp>

#include "user/sh/interpreter.h"
#include "user/sh/test_command.h"

#include <string>
#include <vector>

using namespace FeatherOS::User::Sh;

namespace
{

std::string Run(const std::string& script, int* status = nullptr,
                const std::vector<std::string>& arguments = {})
{
    Shell shell;
    shell.SetArguments("sh", arguments);
    std::string output;
    const int code = shell.ExecuteCaptured(script, &output);
    if (status != nullptr)
    {
        *status = code;
    }
    return output;
}

} // namespace

TEST_CASE("sh run: echo, variables and quoting", "[sh][run]")
{
    CHECK(Run("echo hello   world") == "hello world\n");
    CHECK(Run("x=1; y=\"a b\"; echo $x \"$y\" '$x'") == "1 a b $x\n");
    CHECK(Run("echo -n a; echo b") == "ab\n");
    CHECK(Run("echo -e 'a\\tb'") == "a\tb\n");
    CHECK(Run("printf '%s=%d\\n' a 1 b 2") == "a=1\nb=2\n");
    CHECK(Run("printf '%05d|%x|%c\\n' 3 255 xyz") == "00003|ff|x\n");
}

TEST_CASE("sh run: exit status and lists", "[sh][run]")
{
    int status = 0;
    Run("true && false", &status);
    CHECK(status == 1);
    CHECK(Run("false || echo yes") == "yes\n");
    CHECK(Run("true || echo no; echo end") == "end\n");
    CHECK(Run("false; echo $?") == "1\n");
    CHECK(Run("! false && echo neg") == "neg\n");
    Run("exit 7; echo no", &status);
    CHECK(status == 7);
}

TEST_CASE("sh run: positional parameters", "[sh][run]")
{
    CHECK(Run("echo $# $1 $2 \"$@\"", nullptr, {"a", "b c"}) == "2 a b c a b c\n");
    CHECK(Run("shift; echo $1 $#", nullptr, {"a", "b"}) == "b 1\n");
    CHECK(Run("set -- x y z; echo $# $3") == "3 z\n");
    CHECK(Run("for a in \"$@\"; do echo \"[$a]\"; done", nullptr, {"p q", "r"}) == "[p q]\n[r]\n");
}

TEST_CASE("sh run: if, while, until, for, case", "[sh][run]")
{
    CHECK(Run("if false; then echo a; elif true; then echo b; else echo c; fi") == "b\n");
    CHECK(Run("if false; then echo a; fi; echo $?") == "0\n");
    CHECK(Run("for i in 1 2 3; do echo $i; done") == "1\n2\n3\n");
    CHECK(Run("i=0; while [ $i -lt 3 ]; do i=$((i + 1)); echo $i; done") == "1\n2\n3\n");
    CHECK(Run("i=0; until [ $i -ge 2 ]; do i=$((i + 1)); done; echo $i") == "2\n");
    CHECK(Run("for i in 1 2 3 4; do [ $i = 2 ] && continue; [ $i = 4 ] && break; echo $i; done") ==
          "1\n3\n");
    CHECK(Run("for i in a b; do for j in 1 2; do echo $i$j; [ $j = 1 ] && break 2; done; done") ==
          "a1\n");
    CHECK(Run("case foo.c in *.h) echo h;; *.c|*.cc) echo c;; *) echo x;; esac") == "c\n");
    CHECK(Run("case zz in a) echo a;; esac; echo $?") == "0\n");
    CHECK(Run("x='a b'; case \"$x\" in 'a b') echo quoted;; esac") == "quoted\n");
}

TEST_CASE("sh run: functions and local", "[sh][run]")
{
    CHECK(Run("f() { echo \"$1-$#\"; }; f a b") == "a-2\n");
    CHECK(Run("f() { return 3; }; f; echo $?") == "3\n");
    CHECK(Run("x=out; f() { local x=in; echo $x; }; f; echo $x") == "in\nout\n");
    CHECK(Run("f() { if [ $1 -gt 0 ]; then echo $1; f $(($1 - 1)); fi; }; f 3") == "3\n2\n1\n");
}

TEST_CASE("sh run: command substitution and subshell", "[sh][run]")
{
    CHECK(Run("x=$(echo a b); echo \"[$x]\"") == "[a b]\n");
    CHECK(Run("echo $(echo $(echo deep))") == "deep\n");
    CHECK(Run("x=1; (x=2; echo $x); echo $x") == "2\n1\n");
    CHECK(Run("x=1; { x=2; }; echo $x") == "2\n");
    CHECK(Run("echo `echo bt`") == "bt\n");
    CHECK(Run("x=$(false); echo $?") == "1\n");
}

TEST_CASE("sh run: set -e and options", "[sh][run]")
{
    int status = 0;
    CHECK(Run("set -e; echo a; false; echo b", &status) == "a\n");
    CHECK(status == 1);
    CHECK(Run("set -e; false || echo ok; if false; then :; fi; echo end") == "ok\nend\n");
    CHECK(Run("set -e; ! false; echo end") == "end\n");
    CHECK(Run("set -u; echo $nope; echo no", &status).empty());
    CHECK(status != 0);
}

TEST_CASE("sh run: assignment prefix, export, unset", "[sh][run]")
{
    CHECK(Run("x=1; unset x; echo \"[$x]\"") == "[]\n");
    CHECK(Run("export A=5; echo $A") == "5\n");
    CHECK(Run("A=1 B=2; echo $A$B") == "12\n");
    CHECK(Run("echo ${u:-def} ${u:=set} $u") == "def set set\n");
}

TEST_CASE("sh run: eval, read, test", "[sh][run]")
{
    CHECK(Run("eval 'x=5; echo $x'") == "5\n");
    CHECK(Run("[ -n a ] && [ a = a ] && [ 2 -lt 3 ] && echo t") == "t\n");
    CHECK(Run("[ -z \"\" ] && echo z") == "z\n");
    CHECK(Run("test ! -e /definitely/not/here && echo gone") == "gone\n");
    CHECK(Run("[ a = b ] || echo ne") == "ne\n");
    CHECK(Run("[ 1 -eq 1 -a 2 -eq 2 ] && echo and") == "and\n");
}

TEST_CASE("sh run: here-documents and comments", "[sh][run]")
{
    CHECK(Run("# only a comment\necho a # trailing\n") == "a\n");
    CHECK(Run("echo a \\\nb\n") == "a b\n");
}

TEST_CASE("sh run: syntax error reports status 2", "[sh][run]")
{
    int status = 0;
    Run("if true; then", &status);
    CHECK(status == 2);
}

TEST_CASE("sh test command", "[sh][test]")
{
    std::string error;
    CHECK(EvaluateTest({"a", "=", "a"}, &error) == 0);
    CHECK(EvaluateTest({"a", "!=", "a"}, &error) == 1);
    CHECK(EvaluateTest({}, &error) == 1);
    CHECK(EvaluateTest({"x"}, &error) == 0);
    CHECK(EvaluateTest({"!", "x"}, &error) == 1);
    CHECK(EvaluateTest({"(", "1", "-lt", "2", ")", "-o", "a", "=", "b"}, &error) == 0);
    CHECK(EvaluateTest({"-d", "/"}, &error) == 0);
    CHECK(EvaluateTest({"-f", "/"}, &error) == 1);
    CHECK(EvaluateTest({"3", "-gt", "x"}, &error) == 2);
}

TEST_CASE("sh run: scripts as make writes them", "[sh][run][make]")
{
    CHECK(Run("rm $0\nx=$(echo sub); test \"$x\" = sub && echo ok1 || echo bad1\n") == "ok1\n");
    CHECK(Run("rm $0\nfor i in 1 2 3; do printf \"%s\" $i; done; echo \" ok2\"\n") == "123 ok2\n");
    CHECK(Run("x=$(echo sub); test \"$x\" = sub && echo ok3 || echo bad3") == "ok3\n");
    CHECK(Run("for i in 1 2 3; do printf \"%s\" $i; done; echo \" ok4\"") == "123 ok4\n");
}

TEST_CASE("sh run: getopts walks options and arguments", "[sh][run][getopts]")
{
    const char* loop =
        "while getopts 'ab:c' o; do echo \"$o:$OPTARG\"; done; shift $((OPTIND - 1)); "
        "echo \"rest=$*\"";
    CHECK(Run(loop, nullptr, {"-a", "-b", "val", "file"}) == "a:\nb:val\nrest=file\n");
    CHECK(Run(loop, nullptr, {"-acbx", "--", "-z"}) == "a:\nc:\nb:x\nrest=-z\n");
    CHECK(Run(loop, nullptr, {"-q"}).find("?:") == 0);
    CHECK(Run("getopts ':b:' o -b; echo \"$o:$OPTARG\"") == "::b\n");
}

TEST_CASE("sh run: umask reads and sets", "[sh][run]")
{
    CHECK(Run("umask 027; umask") == "0027\n");
    int status = 0;
    Run("umask 999", &status);
    CHECK(status == 1);
}
