#ifndef REMOTERELAY_H
#define REMOTERELAY_H

// `PicAnnotate --helper-connect`: what SSH starts. Starts the helper where none is at work,
// and then passes on bytes between the connection and the helper's pipe, without looking at
// them. When the connection breaks only this one ends.
int runRelay();

// `--helper-stop`: ends a helper, for a newer version that takes its place. 5 when it trains
// something and goes on.
int runHelperStop();
// `--helper-forget`: the same, and deletes what it has kept: images, trainings, and with
// `everything` also the models and the Python that it brought there.
int runHelperForget(bool everything);

#endif // REMOTERELAY_H
