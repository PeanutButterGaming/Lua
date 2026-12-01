
return {

    id = "console",
    title = "Console",

    contentClass = require(
        "WindowConfigs.WindowContent.Console"
    ),

    placement = {

        dock = "bottom",

        x = 0,
        y = 0,

        width = 800,
        height = 180,

        minWidth = 240,
        minHeight = 100

    },

    floating = {

        width = 800,
        height = 400

    },

    appearance = {

        background = 0x202020,
        titlebar = 0x303030,
        text = 0xFFFFFF

    },

    buttons = {

        close = true,
        detach = true

    },

    behavior = {

        dockable = true,
        detachable = true,
        resizable = true,

        visible = true,
        closeToDock = true

    }

}
