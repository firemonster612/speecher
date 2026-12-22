#pragma once

#include <QByteArray>
#include <QMap>
#include <QRegularExpression>
#include <QTest>

// Every suite linked into speecher_tests, by the name CTest and --suite use.
inline QMap<QByteArray, int (*)(int, char **)> &testSuites()
{
    static QMap<QByteArray, int (*)(int, char **)> suites;
    return suites;
}

struct TestSuiteRegistration {
    TestSuiteRegistration(const char *name, int (*run)(int, char **)) { testSuites().insert(name, run); }
};

// Registers tests/test_<name>.cpp's class. Add <name> to SPEECHER_TEST_SUITES
// in cmake/Tests.cmake, which compiles the file and has CTest run it.
#define SPEECHER_TEST_SUITE(name, Class) \
    static const TestSuiteRegistration registeredSuite(#name, [](int argc, char **argv) { \
        Class suite; \
        return QTest::qExec(&suite, argc, argv); \
    });

// Fails the running test on a warning, such as a QML row assigning an absent
// value to a string, except those about what a bare test binary and its
// computer lack: an app bundle, without which macOS cannot launch it at
// login, the UI's fonts, which the app registers, and a font directory
// under Windows' offscreen platform.
inline void failOnUnexpectedWarnings()
{
    QTest::failOnWarning(QRegularExpression(QStringLiteral(
        "^(?!launch at login reconciliation failed|Populating font family aliases"
        "|QFontDatabase: Cannot find font directory)")));
}
