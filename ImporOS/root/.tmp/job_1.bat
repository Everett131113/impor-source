@echo off
"C:\Users\41482\Desktop\Impor_Master_Files\ImporOS\ImporOS.exe" --app count "a" "b" "a" > "C:\Users\41482\Desktop\Impor_Master_Files\ImporOS\root\.tmp\job_1.out" 2>&1
echo %errorlevel% > "C:\Users\41482\Desktop\Impor_Master_Files\ImporOS\root\.tmp\job_1.rc"
exit
