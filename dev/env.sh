# Read by the scripts here (". env.sh"). Set any of these beforehand to use your own.
#   BM    this repository
#   DEV   these scripts
#   LB    the work folder: images built, test drives and sticks, pictures taken
#   KICK  your Kickstart 3.1 for the A1200, and WB a Workbench floppy image: neither is part of the repository
#   KEY   a file with the machine's network password, for deploy.sh and cycles.sh
: "${BM:=$(cd "$(dirname "$0")" && git rev-parse --show-toplevel)}"
: "${DEV:=$BM/dev}"
: "${LB:=$BM/out/dev}"
: "${KICK:=$LB/kick40068.A1200}"
: "${WB:=$LB/wb.adf}"
: "${KEY:=$HOME/.a1200_key}"
mkdir -p "$LB"
