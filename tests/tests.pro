# All the test programs. run_all.sh builds and runs them.
TEMPLATE = subdirs
SUBDIRS = applib core quality roundtrip export questions models datasets canvas window readahead drafts training inference finders remote

for(test, $$list(core quality roundtrip export questions models datasets canvas window readahead drafts training inference finders remote)): \
    eval($${test}.depends = applib)
