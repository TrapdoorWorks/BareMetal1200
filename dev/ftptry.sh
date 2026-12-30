. "$(dirname "$0")/env.sh"
rm -rf ~/wt/h6 ~/wt/ftptest; mkdir -p ~/wt
cp -r $BM/h6 $BM/ftptest ~/wt/
find ~/wt/h6 ~/wt/ftptest -type f -exec sed -i 's/\r$//' {} +
sh ~/wt/ftptest/run.sh ~/wt/ftpout 2>&1 | grep -iE "speed|fail|error|checks|ok$" | tail -15
