# All the test programs. run_all.sh builds and runs them.
TEMPLATE = subdirs
SUBDIRS = applib core roundtrip export questions models datasets canvas window readahead drafts training inference finders

for(test, $$list(core roundtrip export questions models datasets canvas window readahead drafts training inference finders)): \
    eval($${test}.depends = applib)
