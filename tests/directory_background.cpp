#include "src/Models/DirectoryBackground.h"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QTemporaryDir>
#include "CTestSupport.h"
#include <QThread>
#include <memory>
#include <stdexcept>

class DirectoryBackgroundTests final {
public:
    // The watcher retires before delivery. The handler may release its owner
    // while unwinding and must never prevent a different model from finishing.
    void retiringReceiverDoesNotInterruptOtherModels() {
        auto first=std::make_unique<QObject>();
        QObject other;
        int accepted=0;
        iiSocietyContainer::detail::directoryBackground(first.get(), [] { return 1; },
            [&](int count) { accepted+=count; first.reset(); throw 8; });
        QElapsedTimer elapsed;
        elapsed.start();
        while (first && elapsed.elapsed()<5000) { QCoreApplication::processEvents(); QThread::msleep(1); }
        CTEST_CHECK(!first);
        iiSocietyContainer::detail::directoryBackground(&other, [] { return 2; },
            [&](int count) { accepted+=count; });
        elapsed.restart();
        while (accepted<3 && elapsed.elapsed()<5000) { QCoreApplication::processEvents(); QThread::msleep(1); }
        CTEST_COMPARE(accepted,3);
    }
    // Retain the same owner and pool across a failed disk operation, a
    // throwing notification and a successful operation. Every completion
    // must run exactly once on the receiver thread.
    void failedJobsDoNotBlockTheNextListing() {
        QObject owner;
        QList<int> delivered;
        const auto receive = [&](int value) {
            delivered.append(value);
            if (value == 1) throw 7;
        };
        for (const auto input : {0, 1, 2}) {
            iiSocietyContainer::detail::directoryBackground(&owner,[input] {
                if (!input) throw std::runtime_error("unreadable directory");
                return input;
            }, receive);
            QElapsedTimer elapsed;
            elapsed.start();
            while (delivered.size() <= input && elapsed.elapsed() < 5000) {
                QCoreApplication::processEvents();
                QThread::msleep(1);
            }
            CTEST_COMPARE(delivered.size(), input + 1);
        }
        CTEST_COMPARE(delivered, (QList<int>{0,1,2}));
    }
    void applicationWaitsForDetachedViewWork() {
        QTemporaryDir fixture(QDir::temp().filePath("directory-worker-XXXXXX")); CTEST_CHECK(fixture.isValid());
        const auto completed=fixture.filePath("completed"), callback=fixture.filePath("callback");
        QProcess child; child.start(QCoreApplication::applicationFilePath(),{"--child",completed,callback});
        CTEST_CHECK(child.waitForStarted()); CTEST_CHECK(child.waitForFinished(15000));
        CTEST_COMPARE(child.exitStatus(),QProcess::NormalExit); CTEST_COMPARE(child.exitCode(),0);
        CTEST_CHECK(QFile::exists(completed)); CTEST_CHECK(!QFile::exists(callback));
    }
};

int main(int argc,char **argv) {
    QCoreApplication app(argc,argv);
    const auto args=app.arguments();
    if (args.size()==4 && args.at(1)=="--child") {
        const auto completed=args.at(2), callback=args.at(3);
        auto owner=std::make_unique<QObject>();
        iiSocietyContainer::detail::directoryBackground(owner.get(),[completed] {
            QThread::msleep(300); QFile file(completed);
            return file.open(QIODevice::WriteOnly) && file.write("done")==4;
        },[callback](bool) { QFile file(callback); if(file.open(QIODevice::WriteOnly))file.write("unexpected"); });
        owner.reset();
        return 0;
    }
    society_ctest::CTestRunner runner;
    DirectoryBackgroundTests test;
    runner.run("retiringReceiverDoesNotInterruptOtherModels", [&] { test.retiringReceiverDoesNotInterruptOtherModels(); });
    runner.run("failedJobsDoNotBlockTheNextListing", [&] { test.failedJobsDoNotBlockTheNextListing(); });
    runner.run("applicationWaitsForDetachedViewWork", [&] { test.applicationWaitsForDetachedViewWork(); });
    return runner.result();
}
