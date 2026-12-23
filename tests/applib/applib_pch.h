// Headers that most files of the app read, compiled once for the tests. Few of
// them, as every compiler that runs keeps its own copy in memory. The app itself
// is built without this, so that a missing #include still shows there.
#if defined(__cplusplus)
#include <QHash>
#include <QImage>
#include <QMap>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <QVector>
#include <algorithm>
#include <functional>
#include <memory>
#include <opencv2/core.hpp>
#endif
