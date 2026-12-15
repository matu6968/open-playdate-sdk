local menu = playdate.getSystemMenu()
local dorequest = false

-- the kanji characters here are provided by the font specified by the menuTitleFont entry in pdxinfo, here
-- /System/Fonts/Roobert-20-Medium-extended, which is included in 3.1
menu:addMenuItem("kanji! 編集済み", function() dorequest = true end)
menu:addCheckmarkMenuItem("離れて", function() print("checkmark menu item selected") end)

-- the right-hand side text for "options" type menu items and the (optional) explanation text in the requestAccess
-- dialog uses the font given by menuMessageFont, here the Nontendo-Light-2x font from the game pdx
menu:addOptionsMenuItem("問い合わせ", {"one","two","three"}, function() print("options menu item selected") end)

function requestNetwork()
	print("requesting network access")
	playdate.network.http.requestAccess("google.com", "because I want to")
end

function playdate.update() 
	if dorequest then
		requestNetwork()
		dorequest = false
	end
end
