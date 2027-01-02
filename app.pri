# Everything of the app but main.cpp, for the app itself and for its tests, which
# link the same files as a library (tests/applib).

QT += core gui widgets network svg core-private
CONFIG += c++17
INCLUDEPATH += $$PWD

isEmpty(VERSION): VERSION = 0.6.0
DEFINES += APP_VERSION=\\\"$$VERSION\\\"

# The tests get these files as a library and only need the settings.
!app_library_only {

SOURCES += \
    $$PWD/picannotate.cpp \
    $$PWD/mainwindowactions.cpp \
    $$PWD/picannotate_ai.cpp \
    $$PWD/picannotate_curate.cpp \
    $$PWD/picannotate_explore.cpp \
    $$PWD/picannotate_find.cpp \
    $$PWD/picannotate_media.cpp \
    $$PWD/picannotate_paint.cpp \
    $$PWD/picannotate_remote.cpp \
    $$PWD/picannotate_review.cpp \
    $$PWD/picannotate_scores.cpp \
    $$PWD/picannotate_screens.cpp \
    $$PWD/picannotate_services.cpp \
    $$PWD/picannotate_shapes.cpp \
    $$PWD/picannotate_sound.cpp \
    $$PWD/picannotate_easier.cpp \
    $$PWD/picannotate_track.cpp \
    $$PWD/picannotate_train.cpp \
    $$PWD/picannotate_versions.cpp \
    $$PWD/ai/aiservices.cpp \
    $$PWD/ai/answerrun.cpp \
    $$PWD/ai/autoannotator.cpp \
    $$PWD/ai/autotrackrun.cpp \
    $$PWD/ai/bundledmodels.cpp \
    $$PWD/ai/classproposer.cpp \
    $$PWD/ai/suggestrun.cpp \
    $$PWD/ai/textquestions.cpp \
    $$PWD/ui/suggestdialog.cpp \
    $$PWD/picannotate_suggest.cpp \
    $$PWD/core/textproject.cpp \
    $$PWD/io/textexport.cpp \
    $$PWD/ui/textwindow.cpp \
    $$PWD/ui/videosdialog.cpp \
    $$PWD/ai/chatserver.cpp \
    $$PWD/ai/clipclassifier.cpp \
    $$PWD/ai/clipcontroller.cpp \
    $$PWD/ai/cliptokenizer.cpp \
    $$PWD/ai/cudasetup.cpp \
    $$PWD/ai/detector.cpp \
    $$PWD/ai/detrdetector.cpp \
    $$PWD/ai/draftprompts.cpp \
    $$PWD/ai/draftwriter.cpp \
    $$PWD/ai/exampledetector.cpp \
    $$PWD/ai/followrun.cpp \
    $$PWD/ai/livetrack.cpp \
    $$PWD/ai/partwise.cpp \
    $$PWD/ai/spending.cpp \
    $$PWD/ai/gputrials.cpp \
    $$PWD/ai/graphicscards.cpp \
    $$PWD/ai/imageblob.cpp \
    $$PWD/ai/imageclassifier.cpp \
    $$PWD/ai/imageindex.cpp \
    $$PWD/ai/imagemaker.cpp \
    $$PWD/ai/inferencetypes.cpp \
    $$PWD/ai/keystore.cpp \
    $$PWD/ai/labelcomparison.cpp \
    $$PWD/ai/labelmistakes.cpp \
    $$PWD/ai/maskoutline.cpp \
    $$PWD/ai/modeldownload.cpp \
    $$PWD/ai/modelmanager.cpp \
    $$PWD/ai/modelregistry.cpp \
    $$PWD/ai/modelspec.cpp \
    $$PWD/ai/onnxmetadata.cpp \
    $$PWD/ai/onnxpatch.cpp \
    $$PWD/ai/onnxsession.cpp \
    $$PWD/ai/outlinerun.cpp \
    $$PWD/ai/paligemmamaskencoder.cpp \
    $$PWD/ai/patientframes.cpp \
    $$PWD/ai/predictioncontroller.cpp \
    $$PWD/ai/predictionstore.cpp \
    $$PWD/ai/rfdetrdetector.cpp \
    $$PWD/ai/sam3detector.cpp \
    $$PWD/ai/samcontroller.cpp \
    $$PWD/ai/samsegmenter.cpp \
    $$PWD/ai/samvideo.cpp \
    $$PWD/ai/scorerun.cpp \
    $$PWD/ai/serverdetector.cpp \
    $$PWD/ai/speechserver.cpp \
    $$PWD/ai/tensor.cpp \
    $$PWD/ai/textdetector.cpp \
    $$PWD/ai/textreader.cpp \
    $$PWD/ai/pythondesk.cpp \
    $$PWD/ai/pythonfinder.cpp \
    $$PWD/ai/trainrun.cpp \
    $$PWD/ai/transcriber.cpp \
    $$PWD/ai/vlmcheck.cpp \
    $$PWD/ai/vlmfinder.cpp \
    $$PWD/ai/wordpieces.cpp \
    $$PWD/ai/yolodetector.cpp \
    $$PWD/core/activity.cpp \
    $$PWD/core/annoshape.cpp \
    $$PWD/core/annotationcommands.cpp \
    $$PWD/core/annotationcontroller.cpp \
    $$PWD/core/appsettings.cpp \
    $$PWD/core/datasetchange.cpp \
    $$PWD/core/edithistory.cpp \
    $$PWD/core/fileio.cpp \
    $$PWD/core/frameannotations.cpp \
    $$PWD/core/framecache.cpp \
    $$PWD/core/framequery.cpp \
    $$PWD/core/framesearch.cpp \
    $$PWD/core/imagefoldersource.cpp \
    $$PWD/core/imagetext.cpp \
    $$PWD/core/keypointtemplate.cpp \
    $$PWD/core/labelclass.cpp \
    $$PWD/core/labelschema.cpp \
    $$PWD/core/mediatexts.cpp \
    $$PWD/core/prediction.cpp \
    $$PWD/core/project.cpp \
    $$PWD/core/projectnotes.cpp \
    $$PWD/core/questionwordings.cpp \
    $$PWD/core/screens.cpp \
    $$PWD/core/shapeedits.cpp \
    $$PWD/core/skeletontemplate.cpp \
    $$PWD/core/soundproject.cpp \
    $$PWD/core/tracktimeline.cpp \
    $$PWD/core/tsne.cpp \
    $$PWD/core/videoframesource.cpp \
    $$PWD/core/videotimes.cpp \
    $$PWD/io/classificationformat.cpp \
    $$PWD/io/cocoformat.cpp \
    $$PWD/io/cocorle.cpp \
    $$PWD/io/cvatformat.cpp \
    $$PWD/io/datasetassembler.cpp \
    $$PWD/io/datasetbuilder.cpp \
    $$PWD/io/datasetcheck.cpp \
    $$PWD/io/datasetdetector.cpp \
    $$PWD/io/datasetformat.cpp \
    $$PWD/io/datasetimporter.cpp \
    $$PWD/io/datasetmerge.cpp \
    $$PWD/io/datasetrecipe.cpp \
    $$PWD/io/datasetstatistics.cpp \
    $$PWD/io/detectionscores.cpp \
    $$PWD/io/detectordataset.cpp \
    $$PWD/io/dotaformat.cpp \
    $$PWD/io/edgepath.cpp \
    $$PWD/io/exportcheck.cpp \
    $$PWD/io/exportloop.cpp \
    $$PWD/io/folderscan.cpp \
    $$PWD/io/formatregistry.cpp \
    $$PWD/io/frameexporter.cpp \
    $$PWD/io/framenames.cpp \
    $$PWD/io/imagelikeness.cpp \
    $$PWD/io/imageobjects.cpp \
    $$PWD/io/imagepairs.cpp \
    $$PWD/io/imageparts.cpp \
    $$PWD/io/imagesonlyformat.cpp \
    $$PWD/io/iogeometry.cpp \
    $$PWD/io/labelmeformat.cpp \
    $$PWD/io/labelstudioformat.cpp \
    $$PWD/io/leastsure.cpp \
    $$PWD/io/maskformat.cpp \
    $$PWD/io/maskpaint.cpp \
    $$PWD/io/maskpolygons.cpp \
    $$PWD/io/modelanswers.cpp \
    $$PWD/io/modelruns.cpp \
    $$PWD/io/moreformats.cpp \
    $$PWD/io/motformat.cpp \
    $$PWD/io/projectversions.cpp \
    $$PWD/io/publicdatasets.cpp \
    $$PWD/io/qualitycheck.cpp \
    $$PWD/io/qualityreport.cpp \
    $$PWD/io/nuimagesformat.cpp \
    $$PWD/io/scalabelformat.cpp \
    $$PWD/io/screenexport.cpp \
    $$PWD/io/soundexport.cpp \
    $$PWD/io/soundsamples.cpp \
    $$PWD/io/splitplanner.cpp \
    $$PWD/core/seriesrule.cpp \
    $$PWD/io/customformat.cpp \
    $$PWD/io/customsuggest.cpp \
    $$PWD/io/datasetlayout.cpp \
    $$PWD/io/parquetfile.cpp \
    $$PWD/io/parquetwriter.cpp \
    $$PWD/io/takenout.cpp \
    $$PWD/io/trainingformats.cpp \
    $$PWD/io/plaintree.cpp \
    $$PWD/io/layoutadvice.cpp \
    $$PWD/ai/bytepieces.cpp \
    $$PWD/ai/smalltalker.cpp \
    $$PWD/ui/layoutsdialog.cpp \
    $$PWD/io/vlmdataset.cpp \
    $$PWD/io/vlmformat.cpp \
    $$PWD/io/vlmmodels.cpp \
    $$PWD/io/vlmquestions.cpp \
    $$PWD/io/vlmrecords.cpp \
    $$PWD/io/vlmsyntax.cpp \
    $$PWD/io/vlmtalks.cpp \
    $$PWD/io/vocformat.cpp \
    $$PWD/io/yoloformat.cpp \
    $$PWD/mcp/mcpaccess.cpp \
    $$PWD/mcp/mcphost.cpp \
    $$PWD/mcp/mcphttp.cpp \
    $$PWD/mcp/mcpserver.cpp \
    $$PWD/mcp/mcpstdio.cpp \
    $$PWD/mcp/mcptools.cpp \
    $$PWD/mcp/mcptools_curate.cpp \
    $$PWD/mcp/mcptools_drafts.cpp \
    $$PWD/mcp/mcptools_explore.cpp \
    $$PWD/mcp/mcptools_media.cpp \
    $$PWD/mcp/mcptools_models.cpp \
    $$PWD/mcp/mcptools_project.cpp \
    $$PWD/mcp/mcptools_scores.cpp \
    $$PWD/mcp/mcptools_screens.cpp \
    $$PWD/mcp/mcptools_shapes.cpp \
    $$PWD/mcp/mcptools_sound.cpp \
    $$PWD/mcp/mcptools_texts.cpp \
    $$PWD/mcp/mcptools_versions.cpp \
    $$PWD/remote/codec.cpp \
    $$PWD/remote/computerfacts.cpp \
    $$PWD/remote/helper.cpp \
    $$PWD/remote/helperdisk.cpp \
    $$PWD/remote/helperfiles.cpp \
    $$PWD/remote/helperimages.cpp \
    $$PWD/remote/helpermodels.cpp \
    $$PWD/remote/helperparts.cpp \
    $$PWD/remote/helperpython.cpp \
    $$PWD/remote/helpertraining.cpp \
    $$PWD/remote/helpertunnels.cpp \
    $$PWD/remote/helperweb.cpp \
    $$PWD/remote/helperwork.cpp \
    $$PWD/remote/relay.cpp \
    $$PWD/remote/remotecomputer.cpp \
    $$PWD/remote/remotedetector.cpp \
    $$PWD/remote/remotedisk.cpp \
    $$PWD/remote/remoteimages.cpp \
    $$PWD/remote/remotelink.cpp \
    $$PWD/remote/remotemodel.cpp \
    $$PWD/remote/remoteparts.cpp \
    $$PWD/remote/remotesetup.cpp \
    $$PWD/remote/remotetraining.cpp \
    $$PWD/remote/remotetunnel.cpp \
    $$PWD/remote/remoteweb.cpp \
    $$PWD/remote/remotework.cpp \
    $$PWD/remote/wire.cpp \
    $$PWD/remote/workplace.cpp \
    $$PWD/trackers/cvimageconvert.cpp \
    $$PWD/trackers/detectionlinker.cpp \
    $$PWD/trackers/objecttracker.cpp \
    $$PWD/trackers/trackcontroller.cpp \
    $$PWD/ui/aboutdialog.cpp \
    $$PWD/ui/actionregistry.cpp \
    $$PWD/ui/agentsdialog.cpp \
    $$PWD/ui/aifinddialog.cpp \
    $$PWD/ui/aiservicesdialog.cpp \
    $$PWD/ui/annotationgraphicsview.cpp \
    $$PWD/ui/branding.cpp \
    $$PWD/ui/charts.cpp \
    $$PWD/ui/classeditdialog.cpp \
    $$PWD/ui/classifydialog.cpp \
    $$PWD/ui/classpicker.cpp \
    $$PWD/ui/comparedialog.cpp \
    $$PWD/ui/computersdialog.cpp \
    $$PWD/ui/datasetcheckdialog.cpp \
    $$PWD/ui/customformatdialog.cpp \
    $$PWD/ui/datasetsummarydialog.cpp \
    $$PWD/ui/datasetwizard.cpp \
    $$PWD/ui/detectortrainwindow.cpp \
    $$PWD/ui/dictation.cpp \
    $$PWD/ui/draftsdialog.cpp \
    $$PWD/ui/explorerwindow.cpp \
    $$PWD/ui/exportdatasetdialog.cpp \
    $$PWD/ui/fieldspanel.cpp \
    $$PWD/ui/fieldtable.cpp \
    $$PWD/ui/fieldwalkbar.cpp \
    $$PWD/ui/filechooser.cpp \
    $$PWD/ui/findingsview.cpp \
    $$PWD/ui/findtracksdialog.cpp \
    $$PWD/ui/followdialog.cpp \
    $$PWD/ui/framelistpanel.cpp \
    $$PWD/ui/framenavigator.cpp \
    $$PWD/ui/gallery.cpp \
    $$PWD/ui/historydialog.cpp \
    $$PWD/ui/imageadjustpanel.cpp \
    $$PWD/ui/imageclasspanel.cpp \
    $$PWD/ui/imagepane.cpp \
    $$PWD/ui/importdatasetdialog.cpp \
    $$PWD/ui/labelpanel.cpp \
    $$PWD/ui/lookalikesdialog.cpp \
    $$PWD/ui/makeimagesdialog.cpp \
    $$PWD/ui/mediapanel.cpp \
    $$PWD/ui/mergedialog.cpp \
    $$PWD/ui/mistakesdialog.cpp \
    $$PWD/ui/modelmanagerdialog.cpp \
    $$PWD/ui/multipointshapeitem.cpp \
    $$PWD/ui/outlinedialog.cpp \
    $$PWD/ui/partsdialog.cpp \
    $$PWD/ui/pythondialog.cpp \
    $$PWD/ui/placechooser.cpp \
    $$PWD/ui/placestatus.cpp \
    $$PWD/ui/predictionpanel.cpp \
    $$PWD/ui/preferencesdialog.cpp \
    $$PWD/ui/progressrunner.cpp \
    $$PWD/ui/publicdatasetsdialog.cpp \
    $$PWD/ui/recentpaths.cpp \
    $$PWD/ui/recipedialog.cpp \
    $$PWD/ui/rectshapeitem.cpp \
    $$PWD/ui/reviewbar.cpp \
    $$PWD/ui/runonwidget.cpp \
    $$PWD/ui/scattermap.cpp \
    $$PWD/ui/scorespage.cpp \
    $$PWD/ui/screendesigner.cpp \
    $$PWD/ui/screensdialog.cpp \
    $$PWD/ui/screenview.cpp \
    $$PWD/ui/screenwindow.cpp \
    $$PWD/ui/serverchooser.cpp \
    $$PWD/ui/shapetablepanel.cpp \
    $$PWD/ui/shortcutsdialog.cpp \
    $$PWD/ui/similardialog.cpp \
    $$PWD/ui/soundstrip.cpp \
    $$PWD/ui/soundview.cpp \
    $$PWD/ui/soundwindow.cpp \
    $$PWD/ui/statusinfo.cpp \
    $$PWD/ui/textpanel.cpp \
    $$PWD/ui/theme.cpp \
    $$PWD/ui/thumbnails.cpp \
    $$PWD/ui/commandfinder.cpp \
    $$PWD/ui/trackpanel.cpp \
    $$PWD/ui/trainingplace.cpp \
    $$PWD/ui/trainingwordsdialog.cpp \
    $$PWD/ui/trainwindow.cpp \
    $$PWD/ui/versionsdialog.cpp \
    $$PWD/ui/vertexhandle.cpp \
    $$PWD/ui/vlmcheckpage.cpp \
    $$PWD/ui/welcomeoverlay.cpp

HEADERS += \
    $$PWD/picannotate.h \
    $$PWD/mainwindowactions.h \
    $$PWD/ai/aiservices.h \
    $$PWD/ai/answerrun.h \
    $$PWD/ai/autoannotator.h \
    $$PWD/ai/autotrackrun.h \
    $$PWD/ai/bundledmodels.h \
    $$PWD/ai/chatserver.h \
    $$PWD/ai/clipclassifier.h \
    $$PWD/ai/clipcontroller.h \
    $$PWD/ai/cliptokenizer.h \
    $$PWD/ai/cudasetup.h \
    $$PWD/ai/detector.h \
    $$PWD/ai/detrdetector.h \
    $$PWD/ai/draftprompts.h \
    $$PWD/ai/draftwriter.h \
    $$PWD/ai/exampledetector.h \
    $$PWD/ai/followrun.h \
    $$PWD/ai/livetrack.h \
    $$PWD/ai/partwise.h \
    $$PWD/ai/spending.h \
    $$PWD/ai/gputrials.h \
    $$PWD/ai/graphicscards.h \
    $$PWD/ai/imageblob.h \
    $$PWD/ai/imageclassifier.h \
    $$PWD/ai/imageindex.h \
    $$PWD/ai/imagemaker.h \
    $$PWD/ai/inferencetypes.h \
    $$PWD/ai/keystore.h \
    $$PWD/ai/labelcomparison.h \
    $$PWD/ai/labelmistakes.h \
    $$PWD/ai/maskoutline.h \
    $$PWD/ai/modeldownload.h \
    $$PWD/ai/modelmanager.h \
    $$PWD/ai/modelregistry.h \
    $$PWD/ai/modelspec.h \
    $$PWD/ai/onnxmetadata.h \
    $$PWD/ai/onnxpatch.h \
    $$PWD/ai/onnxsession.h \
    $$PWD/ai/outlinerun.h \
    $$PWD/ai/paligemmamaskencoder.h \
    $$PWD/ai/patientframes.h \
    $$PWD/ai/predictioncontroller.h \
    $$PWD/ai/predictionstore.h \
    $$PWD/ai/rfdetrdetector.h \
    $$PWD/ai/sam3detector.h \
    $$PWD/ai/samcontroller.h \
    $$PWD/ai/samsegmenter.h \
    $$PWD/ai/samvideo.h \
    $$PWD/ai/scorerun.h \
    $$PWD/ai/serverdetector.h \
    $$PWD/ai/speechserver.h \
    $$PWD/ai/tensor.h \
    $$PWD/ai/textdetector.h \
    $$PWD/ai/textreader.h \
    $$PWD/ai/pythondesk.h \
    $$PWD/ai/pythonfinder.h \
    $$PWD/ai/trainrun.h \
    $$PWD/ai/transcriber.h \
    $$PWD/ai/vlmcheck.h \
    $$PWD/ai/vlmfinder.h \
    $$PWD/ai/wordpieces.h \
    $$PWD/ai/yolodetector.h \
    $$PWD/core/activity.h \
    $$PWD/core/annoshape.h \
    $$PWD/core/annotationcommands.h \
    $$PWD/core/annotationcontroller.h \
    $$PWD/core/appsettings.h \
    $$PWD/core/datasetchange.h \
    $$PWD/core/datasetsplit.h \
    $$PWD/core/edithistory.h \
    $$PWD/core/fileio.h \
    $$PWD/core/frameannotations.h \
    $$PWD/core/framecache.h \
    $$PWD/core/framequery.h \
    $$PWD/core/framesearch.h \
    $$PWD/core/framesource.h \
    $$PWD/core/imagefoldersource.h \
    $$PWD/core/imagetext.h \
    $$PWD/core/keypointtemplate.h \
    $$PWD/core/labelclass.h \
    $$PWD/core/labelschema.h \
    $$PWD/core/mediatexts.h \
    $$PWD/core/naturalorder.h \
    $$PWD/core/prediction.h \
    $$PWD/core/project.h \
    $$PWD/core/projectnotes.h \
    $$PWD/core/questionwordings.h \
    $$PWD/core/screens.h \
    $$PWD/core/shapeedits.h \
    $$PWD/core/skeletontemplate.h \
    $$PWD/core/soundproject.h \
    $$PWD/core/tracktimeline.h \
    $$PWD/core/tsne.h \
    $$PWD/core/videoframesource.h \
    $$PWD/core/videotimes.h \
    $$PWD/io/classificationformat.h \
    $$PWD/io/cocoformat.h \
    $$PWD/io/cocorle.h \
    $$PWD/io/cvatformat.h \
    $$PWD/io/datasetassembler.h \
    $$PWD/io/datasetbuilder.h \
    $$PWD/io/datasetcheck.h \
    $$PWD/io/datasetdetector.h \
    $$PWD/io/datasetformat.h \
    $$PWD/io/datasetimporter.h \
    $$PWD/io/datasetmerge.h \
    $$PWD/io/datasetrecipe.h \
    $$PWD/io/datasetstatistics.h \
    $$PWD/io/detectionscores.h \
    $$PWD/io/detectordataset.h \
    $$PWD/io/dotaformat.h \
    $$PWD/io/edgepath.h \
    $$PWD/io/exportcheck.h \
    $$PWD/io/exportloop.h \
    $$PWD/io/folderscan.h \
    $$PWD/io/formatregistry.h \
    $$PWD/io/frameexporter.h \
    $$PWD/io/framenames.h \
    $$PWD/io/imagelikeness.h \
    $$PWD/io/imageobjects.h \
    $$PWD/io/imagepairs.h \
    $$PWD/io/imageparts.h \
    $$PWD/io/imagesonlyformat.h \
    $$PWD/io/iogeometry.h \
    $$PWD/io/labelmeformat.h \
    $$PWD/io/labelstudioformat.h \
    $$PWD/io/leastsure.h \
    $$PWD/io/maskformat.h \
    $$PWD/io/maskpaint.h \
    $$PWD/io/maskpolygons.h \
    $$PWD/io/modelanswers.h \
    $$PWD/io/modelruns.h \
    $$PWD/io/moreformats.h \
    $$PWD/io/motformat.h \
    $$PWD/io/parallelfor.h \
    $$PWD/io/projectversions.h \
    $$PWD/io/publicdatasets.h \
    $$PWD/io/qualitycheck.h \
    $$PWD/io/qualityreport.h \
    $$PWD/io/nuimagesformat.h \
    $$PWD/io/scalabelformat.h \
    $$PWD/io/screenexport.h \
    $$PWD/io/soundexport.h \
    $$PWD/io/soundsamples.h \
    $$PWD/io/splitplanner.h \
    $$PWD/core/seriesrule.h \
    $$PWD/io/customformat.h \
    $$PWD/ai/classproposer.h \
    $$PWD/ai/suggestrun.h \
    $$PWD/ai/textquestions.h \
    $$PWD/ui/suggestdialog.h \
    $$PWD/core/textproject.h \
    $$PWD/io/textexport.h \
    $$PWD/ui/textwindow.h \
    $$PWD/ui/videosdialog.h \
    $$PWD/io/datasetlayout.h \
    $$PWD/io/parquetfile.h \
    $$PWD/io/parquetwriter.h \
    $$PWD/io/takenout.h \
    $$PWD/io/trainingformats.h \
    $$PWD/io/plaintree.h \
    $$PWD/io/layoutadvice.h \
    $$PWD/ai/bytepieces.h \
    $$PWD/ai/smalltalker.h \
    $$PWD/ui/layoutsdialog.h \
    $$PWD/io/steadychance.h \
    $$PWD/io/vlmdataset.h \
    $$PWD/io/vlmformat.h \
    $$PWD/io/vlmmodels.h \
    $$PWD/io/vlmquestions.h \
    $$PWD/io/vlmrecords.h \
    $$PWD/io/vlmsyntax.h \
    $$PWD/io/vlmtalks.h \
    $$PWD/io/vocformat.h \
    $$PWD/io/yoloformat.h \
    $$PWD/mcp/mcpaccess.h \
    $$PWD/mcp/mcphost.h \
    $$PWD/mcp/mcphttp.h \
    $$PWD/mcp/mcpserver.h \
    $$PWD/mcp/mcpstdio.h \
    $$PWD/mcp/mcptools.h \
    $$PWD/mcp/mcptools_p.h \
    $$PWD/remote/codec.h \
    $$PWD/remote/computerfacts.h \
    $$PWD/remote/helper.h \
    $$PWD/remote/helperdisk.h \
    $$PWD/remote/helperfiles.h \
    $$PWD/remote/helperimages.h \
    $$PWD/remote/helpermodels.h \
    $$PWD/remote/helperparts.h \
    $$PWD/remote/helperpython.h \
    $$PWD/remote/helpertraining.h \
    $$PWD/remote/helpertunnels.h \
    $$PWD/remote/helperweb.h \
    $$PWD/remote/helperwork.h \
    $$PWD/remote/relay.h \
    $$PWD/remote/remotecomputer.h \
    $$PWD/remote/remotedetector.h \
    $$PWD/remote/remotedisk.h \
    $$PWD/remote/remoteimages.h \
    $$PWD/remote/remotelink.h \
    $$PWD/remote/remotemodel.h \
    $$PWD/remote/remoteparts.h \
    $$PWD/remote/remotesetup.h \
    $$PWD/remote/remotetraining.h \
    $$PWD/remote/remotetunnel.h \
    $$PWD/remote/remoteweb.h \
    $$PWD/remote/remotework.h \
    $$PWD/remote/wire.h \
    $$PWD/remote/workplace.h \
    $$PWD/trackers/cvimageconvert.h \
    $$PWD/trackers/detectionlinker.h \
    $$PWD/trackers/objecttracker.h \
    $$PWD/trackers/trackcontroller.h \
    $$PWD/ui/aboutdialog.h \
    $$PWD/ui/actionregistry.h \
    $$PWD/ui/agentsdialog.h \
    $$PWD/ui/aifinddialog.h \
    $$PWD/ui/aiservicesdialog.h \
    $$PWD/ui/annotationgraphicsview.h \
    $$PWD/ui/branding.h \
    $$PWD/ui/canvasutil.h \
    $$PWD/ui/charts.h \
    $$PWD/ui/classeditdialog.h \
    $$PWD/ui/classifydialog.h \
    $$PWD/ui/classpicker.h \
    $$PWD/ui/comparedialog.h \
    $$PWD/ui/computersdialog.h \
    $$PWD/ui/datasetcheckdialog.h \
    $$PWD/ui/customformatdialog.h \
    $$PWD/ui/datasetsummarydialog.h \
    $$PWD/ui/datasetwizard.h \
    $$PWD/ui/detectortrainwindow.h \
    $$PWD/ui/dictation.h \
    $$PWD/ui/draftsdialog.h \
    $$PWD/ui/explorerwindow.h \
    $$PWD/ui/exportdatasetdialog.h \
    $$PWD/ui/fieldspanel.h \
    $$PWD/ui/fieldtable.h \
    $$PWD/ui/fieldwalkbar.h \
    $$PWD/ui/filechooser.h \
    $$PWD/ui/findingsview.h \
    $$PWD/ui/findtracksdialog.h \
    $$PWD/ui/followdialog.h \
    $$PWD/ui/framelistpanel.h \
    $$PWD/ui/framenavigator.h \
    $$PWD/ui/gallery.h \
    $$PWD/ui/historydialog.h \
    $$PWD/ui/imageadjustpanel.h \
    $$PWD/ui/imageclasspanel.h \
    $$PWD/ui/imagepane.h \
    $$PWD/ui/importdatasetdialog.h \
    $$PWD/ui/labelpanel.h \
    $$PWD/ui/lookalikesdialog.h \
    $$PWD/ui/losschart.h \
    $$PWD/ui/makeimagesdialog.h \
    $$PWD/ui/mediapanel.h \
    $$PWD/ui/mergedialog.h \
    $$PWD/ui/mistakesdialog.h \
    $$PWD/ui/modelmanagerdialog.h \
    $$PWD/ui/multipointshapeitem.h \
    $$PWD/ui/outlinedialog.h \
    $$PWD/ui/partsdialog.h \
    $$PWD/ui/pythondialog.h \
    $$PWD/ui/placechooser.h \
    $$PWD/ui/placestatus.h \
    $$PWD/ui/predictionpanel.h \
    $$PWD/ui/preferencesdialog.h \
    $$PWD/ui/progressrunner.h \
    $$PWD/ui/publicdatasetsdialog.h \
    $$PWD/ui/recentpaths.h \
    $$PWD/ui/recipedialog.h \
    $$PWD/ui/rectshapeitem.h \
    $$PWD/ui/reviewbar.h \
    $$PWD/ui/runonwidget.h \
    $$PWD/ui/scattermap.h \
    $$PWD/ui/scorespage.h \
    $$PWD/ui/screendesigner.h \
    $$PWD/ui/screensdialog.h \
    $$PWD/ui/screenview.h \
    $$PWD/ui/screenwindow.h \
    $$PWD/ui/serverchooser.h \
    $$PWD/ui/shapetablepanel.h \
    $$PWD/ui/shortcutsdialog.h \
    $$PWD/ui/similardialog.h \
    $$PWD/ui/soundstrip.h \
    $$PWD/ui/soundview.h \
    $$PWD/ui/soundwindow.h \
    $$PWD/ui/statusinfo.h \
    $$PWD/ui/textpanel.h \
    $$PWD/ui/theme.h \
    $$PWD/ui/thumbnails.h \
    $$PWD/ui/commandfinder.h \
    $$PWD/ui/trackpanel.h \
    $$PWD/ui/trainingplace.h \
    $$PWD/ui/trainingwordsdialog.h \
    $$PWD/ui/trainwindow.h \
    $$PWD/ui/versionsdialog.h \
    $$PWD/ui/vertexhandle.h \
    $$PWD/ui/vlmcheckpage.h \
    $$PWD/ui/welcomeoverlay.h

FORMS += \
    $$PWD/picannotate.ui

}

win32: LIBS += -ldwmapi

# Recordings: playing, speaking into the microphone, and all kinds of files but WAV.
qtHaveModule(multimedia) {
    QT += multimedia
    DEFINES += PICANNOTATE_WITH_MULTIMEDIA
}

# Keys of AI services go into the system's own password store (ai/keystore).
win32: LIBS += -ladvapi32
macx: LIBS += -framework Security -framework CoreFoundation
linux:qtHaveModule(dbus) {
    QT += dbus
    DEFINES += PICANNOTATE_WITH_DBUS
}

# Qt 6.11.0 uses an instruction of Apple's chips whose header it does not include, which
# compilers since Xcode 26 no longer forgive.
macx {
    # Qt could also build for Intel Macs, but ONNX Runtime no longer does.
    QMAKE_APPLE_DEVICE_ARCHS = arm64
    QMAKE_CXXFLAGS += -include arm_acle.h
}

win32-g++ {
    # MinGW cannot link the MSVC OpenCV below (different C++ ABI); it needs an
    # OpenCV built with the same compiler. docs/BUILDING_MINGW.md shows how to
    # build one from C:/OpenCV/sources. Point at it with OPENCV_MINGW_DIR, as an
    # environment variable or a qmake argument.
    isEmpty(OPENCV_MINGW_DIR): OPENCV_MINGW_DIR = $$(OPENCV_MINGW_DIR)
    isEmpty(OPENCV_MINGW_DIR): OPENCV_MINGW_DIR = C:/OpenCV/mingw64
    !exists($$OPENCV_MINGW_DIR/include/opencv2/core.hpp): \
        error("No MinGW OpenCV at $$OPENCV_MINGW_DIR. See docs/BUILDING_MINGW.md.")
    INCLUDEPATH += $$OPENCV_MINGW_DIR/include
    # Its name ends in the version: opencv_world490, opencv_world4140.
    OPENCV_WORLD = $$files($$OPENCV_MINGW_DIR/x64/mingw/lib/libopencv_world*.dll.a)
    OPENCV_WORLD = $$basename(OPENCV_WORLD)
    OPENCV_WORLD = $$replace(OPENCV_WORLD, "^lib", "")
    OPENCV_WORLD = $$replace(OPENCV_WORLD, "\\.dll\\.a$", "")
    LIBS += -L$$OPENCV_MINGW_DIR/x64/mingw/lib -l$$first(OPENCV_WORLD)
} else: win32 {
    INCLUDEPATH += C:/OpenCV/build/include
    LIBS += -LC:/OpenCV/build/x64/vc16/lib
    CONFIG(debug, debug|release) {
        LIBS += -lopencv_world490d
    } else {
        LIBS += -lopencv_world490
    }
} else {
    # Linux and Mac: the system's OpenCV (libopencv-dev, or Homebrew's opencv), or one
    # that tools/package/opencv.sh made and PKG_CONFIG_PATH leads to. Only the parts the
    # app uses are linked, as the package lists every module there is.
    !system(pkg-config --exists opencv4): \
        error("OpenCV was not found. On Ubuntu: sudo apt install libopencv-dev pkg-config. On a Mac: brew install opencv pkgconf")
    QMAKE_CXXFLAGS += $$system(pkg-config --cflags opencv4)
    OPENCV_LIB_DIR = $$system(pkg-config --variable=libdir opencv4)
    LIBS += -L$$OPENCV_LIB_DIR -lopencv_dnn -lopencv_videoio -lopencv_video \
            -lopencv_imgcodecs -lopencv_imgproc -lopencv_core
}

# ---------------------------------------------------------------------------
# ONNX Runtime — optional.
#
# SAM and CLIP need it: their graphs use dynamic shapes and ops (GridSample,
# ScatterND) that OpenCV's DNN module does not implement, and so does the text
# reader. YOLO runs through it too, about three times as fast as through
# cv::dnn, which takes over in a build without it.
#
# The dependency is optional on purpose. Without it the project still builds and
# every ORT-backed feature reports why it is unavailable instead of vanishing —
# a fresh clone compiles before anyone has downloaded a 30MB SDK.
#
# Point it at an unpacked release (onnxruntime-win-x64-<version>, -linux-x64-,
# -osx-arm64-; 1.24.4 or later), either by setting an ONNXRUNTIME_DIR environment
# variable or by passing it to qmake:
#     qmake ONNXRUNTIME_DIR=C:/onnxruntime
#
# Graphics cards need nothing here: their parts are libraries of their own, which
# the program loads from its folder gpu/ (see PicAnnotate.pro and docs/GRAPHICS_CARDS.md).
# ---------------------------------------------------------------------------
isEmpty(ONNXRUNTIME_DIR): ONNXRUNTIME_DIR = $$(ONNXRUNTIME_DIR)
isEmpty(ONNXRUNTIME_DIR) {
    win32: ONNXRUNTIME_DIR = C:/onnxruntime
    else: ONNXRUNTIME_DIR = /opt/onnxruntime
}

exists($$ONNXRUNTIME_DIR/include/onnxruntime_cxx_api.h) {
    message("ONNX Runtime found at $$ONNXRUNTIME_DIR — SAM and CLIP enabled.")
    DEFINES += HAVE_ONNXRUNTIME
    INCLUDEPATH += $$ONNXRUNTIME_DIR/include
    LIBS += -L$$ONNXRUNTIME_DIR/lib -lonnxruntime
} else {
    message("ONNX Runtime not found at $$ONNXRUNTIME_DIR — building without SAM/CLIP.")
    message("  See docs/AI_SETUP.md to enable them.")
}

