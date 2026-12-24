#!/usr/bin/env bash
# Installs Ubuntu packages on GitHub's computers, also on days when the server is slow.
#
#   bash .github/packages.sh PACKAGE...
#
# Usually 100 MB come in two seconds; on a bad day not in ten minutes, or the server stops in
# the middle. Every try keeps what it has fetched, and after the first one Ubuntu's own server
# is asked instead of the one that GitHub has chosen.
set -u
patience=(-o Acquire::Retries=3 -o Acquire::http::Timeout=20 -o Acquire::https::Timeout=20)
mirrors=/etc/apt/apt-mirrors.txt
for try in 1 2 3 4 5 6; do
    if sudo timeout -k 10 180 apt-get "${patience[@]}" update -q \
       && sudo DEBIAN_FRONTEND=noninteractive timeout -k 10 300 apt-get "${patience[@]}" install -y -q --no-install-recommends "$@"; then
        exit 0
    fi
    echo "try $try did not end well"
    sudo dpkg --configure -a
    if [ -f "$mirrors" ] && grep -qv azure "$mirrors"; then sudo sed -i '/azure/d' "$mirrors"; fi
    sleep 5
done
echo "The packages could not be installed."
exit 1
