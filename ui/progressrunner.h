#ifndef PROGRESSRUNNER_H
#define PROGRESSRUNNER_H

#include <functional>

class QString;
class QWidget;

// Runs long work on a worker thread behind a modal progress dialog with a Cancel
// button, and returns once the work has finished.
//
// The work receives a progress callback taking (done, total); it returns false
// once the user has pressed Cancel, and the work is expected to stop soon
// after. The dialog waits for that. The windows stay responsive (they repaint,
// the dialog updates) but take no input from the first moment to the last, so the
// user cannot change what the work is reading.
namespace ProgressRunner {

using Progress = std::function<bool(int done, int total)>;

// `label` may contain %1 and %2 for done and total.
void run(QWidget *parent, const QString &title, const QString &label,
         const std::function<void(const Progress &)> &work);

} // namespace ProgressRunner

#endif // PROGRESSRUNNER_H
