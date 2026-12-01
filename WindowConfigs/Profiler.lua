
return {

    id = "profiler",
    title = "Performance Profiler",

    contentClass = require(
        "WindowConfigs.WindowContent.Profiler"
    ),

    placement = {

        dock = "bottom",

        x = 0,
        y = 0,

        width = 1000,
        height = 300,

        minWidth = 320,
        minHeight = 200

    },

    floating = {

        width = 1000,
        height = 500

    },

    appearance = {

        background = 0x181A1E,
        titlebar = 0x30343A,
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

    },

    graph = {

        history = 120,
        refreshRate = 10,

        autoScale = true,
        maxTime = 16.67,

        background = 0x101215FF,
        gridColor = 0x343B44FF,
        textColor = 0xAAB3C0FF,
        horizontalGridLines = 4,
        verticalGridLines = 6,
        lineWidth = 1.5,

        channels = {

            logic = {
                visible = true,
                color = 0x65B9FFFF
            },

            ui = {
                visible = true,
                color = 0xE9B765FF
            },

            total = {
                visible = false,
                color = 0x81CF9CFF
            },

            interval = {
                visible = false,
                color = 0xCB91FFFF
            }

        }

    }

}
