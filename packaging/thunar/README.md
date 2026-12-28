# Thunar custom actions

Thunar reads custom actions from one file per user, `~/.config/Thunar/uca.xml`,
which replaces the system-wide file as a whole. A package therefore cannot add
entries for everybody. Turn them on in 7zipLX under **Tools → Options →
Integration → Thunar**, or run:

```bash
7ziplx --install-menus      # and --remove-menus
```

Your own actions are kept, a first change saves `uca.xml.7ziplx.bak`, and a user
without the file gets the system's default actions along with 7zipLX's. Thunar
4.18 and newer shows a **7-Zip** submenu; older versions list the entries as
"7-Zip: Extract Here" and so on.
