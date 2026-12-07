#!/usr/bin/env bash

echo "Uninstalling Unwanted Packages"

filename="packages.txt"
selinux_changed=0

# Cleanup function: Script complete, error, ya Ctrl+C par SELinux ko wapas Enforce karega
function cleanup() {
    if [ "$selinux_changed" -eq 1 ]; then
        echo ""
        echo "Restoring SELinux to Enforcing mode..."
        sudo setenforce 1 2>/dev/null
        echo "Current SELinux status: $(sudo getenforce 2>/dev/null)"
    fi
}

# EXIT, ERR (error), INT (Ctrl+C), aur TERM signals par cleanup function trigger hoga
trap cleanup EXIT ERR INT TERM

if [ ! -f "$filename" ]; then
    echo "Error: $filename not found!"
    exit 1
fi

function removepackages() {
    local method="$1"
    local index=1

    # Agar ROOT method hai, to SELinux ko Permissive karein
    if [ "$method" = "1" ]; then
        current_se=$(sudo getenforce 2>/dev/null)
        if [ "$current_se" = "Enforcing" ]; then
            echo "Setting SELinux to Permissive..."
            if sudo setenforce 0; then
                selinux_changed=1
                echo "SELinux is now Permissive."
            else
                echo "Warning: Failed to set SELinux to Permissive. Continuing anyway..."
            fi
        fi
        installed_list=$(sudo pm list packages --user 0)
    elif [ "$method" = "2" ]; then
        installed_list=$(adb shell pm list packages --user 0)
    else
        echo "Invalid selection!"
        return 1
    fi

    # Windows carriage returns (\r) hatayein
    installed_list=$(echo "$installed_list" | tr -d '\r')

    while IFS= read -r pac || [ -n "$pac" ]; do
        # Whitespace aur carriage returns saaf karein
        pac=$(echo "$pac" | tr -d '\r' | xargs)
        
        # Khali lines ya comments skip karein
        [[ -z "$pac" || "$pac" == \#* ]] && continue

        # Check karein ki package system me installed hai ya nahi
        if echo "$installed_list" | grep -qx "package:$pac"; then
            echo "No.$index: $pac found. Uninstalling..."
            if [ "$method" = "1" ]; then
                sudo pm uninstall --user 0 -k "$pac"
            else
                adb shell pm uninstall --user 0 -k "$pac"
            fi
        else
            echo "No.$index: $pac is NOT installed. Skipping..."
        fi
        
        ((index++))
    done < "$filename"
}

function checkroot() {
    printf "Is your device rooted? (y/N): "
    read -r r
    if [[ "$r" == "y" || "$r" == "Y" ]]; then
        if [ -f "$PREFIX/bin/sudo" ]; then
            removepackages "1"
        else
            printf "Install tsu first.\nDo you want to install it? (y/N): "
            read -r p
            if [[ "$p" == "y" || "$p" == "Y" ]]; then
                pkg install tsu -y
                removepackages "1"
            else
                echo "Please use ADB instead."
            fi
        fi
    else
        echo "You need a rooted device or you must use ADB."
    fi
}

function select_method() {
    printf "Select 1 for ROOT and 2 for ADB: "
    read -r r
    if [ "$r" = "1" ]; then
        checkroot
    elif [ "$r" = "2" ]; then
        if [ -f "$PREFIX/bin/adb" ]; then
            adb devices
            removepackages "2"
        else
            echo "Install adb or connect your device first."
        fi
    else
        echo "Invalid option."
    fi
}

select_method
