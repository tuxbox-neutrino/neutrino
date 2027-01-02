/*
	$port: menue.h,v 1.91 2010/12/08 19:49:30 tuxbox-cvs Exp $

	Neutrino-GUI  -   DBoxII-Project

	Copyright (C) 2001 Steffen Hehn 'McClean'
	Homepage: http://dbox.cyberphoria.org/

	Kommentar:

	Diese GUI wurde von Grund auf neu programmiert und sollte nun vom
	Aufbau und auch den Ausbaumoeglichkeiten gut aussehen. Neutrino basiert
	auf der Client-Server Idee, diese GUI ist also von der direkten DBox-
	Steuerung getrennt. Diese wird dann von Daemons uebernommen.


	License: GPL

	This program is free software; you can redistribute it and/or modify
	it under the terms of the GNU General Public License as published by
	the Free Software Foundation; either version 2 of the License, or
	(at your option) any later version.

	This program is distributed in the hope that it will be useful,
	but WITHOUT ANY WARRANTY; without even the implied warranty of
	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
	GNU General Public License for more details.

	You should have received a copy of the GNU General Public License
	along with this program; if not, write to the 
	Free Software Foundation, Inc., 51 Franklin St, Fifth Floor,
	Boston, MA  02110-1301, USA.
*/


#ifndef __MENU__
#define __MENU__

#include <sys/types.h> /* uint */
#include <driver/neutrino_msg_t.h>
#include <system/localize.h>
#include <gui/widget/buttons.h>
#include <gui/widget/icons.h>
#include <gui/plugins.h>
#include <gui/components/cc.h>
#include <string>
#include <vector>
#include <neutrino_menue.h>
#include "menue_target.h"
extern "C" {
#include <lua.h>
#include <lauxlib.h>
#include <lualib.h>
}

#define NO_WIDGET_ID -1

typedef int mn_widget_id_t;
typedef int menu_item_disable_cond_t;

class CFrameBuffer;
class CMenuWidget;
struct menu_return
{
	enum
		{
			RETURN_NONE	= 0,
			RETURN_REPAINT 	= 1,
			RETURN_EXIT 	= 2,
			RETURN_EXIT_ALL = 4,
			RETURN_EXIT_REPAINT = 5
		};
};

enum
{
	DCOND_MODE_NONE 	= 1,
	// Neutrino modes
	DCOND_MODE_TV 		= 2,
	DCOND_MODE_RADIO  	= 4,
	DCOND_MODE_TS 		= 8,
	// record modes
	DCOND_MODE_REC 		= 16,
	DCOND_MODE_TSHIFT	= 32
}/*menu_item_disable_cond_t*/;

class CChangeObserver
{
	public:
		virtual ~CChangeObserver(){}
		virtual bool changeNotify(const neutrino_locale_t /*OptionName*/, void * /*Data*/)
		{
			return false;
		}
		virtual bool changeNotify(const std::string & /*OptionName*/, void * /*Data*/)
		{
			return false;
		}
		virtual bool changeNotify(lua_State * /*L*/, const std::string & /*luaId*/, const std::string & /*luaAction*/, void * /*Data*/)
		{
			return false;
		}
};

class CActivateObserver
{
	public:
		virtual ~CActivateObserver(){}
		virtual void activateNotify(const neutrino_locale_t /*OptionName*/) {}
};


class CMenuItem : public  CComponentsSignals
{
	private:
		void setIconName();
		CMenuWidget* parent_widget;
	protected:
		int x, y, dx, offx, name_start_x;
		bool used;
		fb_pixel_t item_color, item_bgcolor;
		bool initNeutrinoModeCondition(const int& stb_mode);
		bool initRecordModeCondition(const int& rec_mode);
		void initItemColors(const bool select_mode);
		lua_State	*luaState;
		std::string	luaAction;
		std::string	luaId;
		neutrino_locale_t name;
		std::string nameString;
		std::string descString;
		CActivateObserver * actObserv;

		bool has_option_icon;
		void handleOptionIcon(const std::string& str_option);
		const char* getValName(const neutrino_locale_t& Option, const char* ValName);
	public:
		std::string	type_name;
		int		height;
		bool		active, current_active;
		bool		marked;
		bool		inert;
		bool		isStatic;
		bool 		directKeyOK;
		neutrino_msg_t 	directKey;
		neutrino_msg_t 	msg;
		const char *	iconName;
		const char *	selected_iconName;
		const char *	iconName_Info_right;
		std::string	hintIcon;
		std::string	hintText;
		neutrino_locale_t hint;

		CMenuItem(bool Active = true, neutrino_msg_t DirectKey = RC_NOKEY, const char * const IconName= NULL, const char * const IconName_Info_right = NULL, bool IsStatic = false);

		virtual ~CMenuItem(){}
		
		virtual void isUsed(void)
		{
			used = true;
		}
		
		void init(const int X, const int Y, const int DX, const int OFFX);

		virtual int paint (bool selected = false) = 0;
		virtual int getHeight(void);
		virtual int getWidth(void)
		{
			return 0;
		}
		virtual int getYPosition(void) const { return y; }

		virtual bool isSelectable(void) const { return (active && current_active); }

		virtual int exec(CMenuTarget* /*parent*/)
		{
			return 0;
		}
		virtual void setActive(const bool Active);
		virtual void setMarked(const bool Marked);
		virtual void setInert(const bool Inert);

		virtual void paintItemButton(const bool select_mode, int item_height, const char * const icon_Name = NEUTRINO_ICON_BUTTON_RIGHT);

		virtual void prepareItem(const bool select_mode, const int &item_height);

		virtual void setItemButton(const char * const icon_Name, const bool is_select_button = false);
		
		virtual void paintItemCaption(const bool select_mode, const char * right_text=NULL, const fb_pixel_t right_bgcol=0);

		virtual void paintItemSlider( const bool select_mode, const int &item_height, const int &optionvalue, const int &factor, const char * left_text=NULL, const char * right_text=NULL);

		virtual int isMenueOptionChooser(void) const{return 0;}
		void setHint(const char * const icon, const neutrino_locale_t text) { hintIcon = icon ? icon : ""; hint = text; }
		void setHint(const char * const icon, const std::string &text) { hintIcon = icon ? icon : ""; hintText = text; }

		void setLua(lua_State *_luaState, std::string &_luaAction, std::string &_luaId) { luaState = _luaState; luaAction = _luaAction; luaId = _luaId; };
		virtual const char *getName();
		virtual void setName(const std::string& text);
		virtual void setName(const neutrino_locale_t text);
		sigc::signal<void> OnPaintItem;
		virtual std::string getDescription();
		virtual void setDescription(const std::string& text);
		virtual void setDescription(const neutrino_locale_t locale_text);
		virtual int getDescriptionHeight(void);
		void setActivateObserver(CActivateObserver * Observ) { actObserv = Observ; }
		void activateNotify(void);
		virtual void disableByCondition(const menu_item_disable_cond_t& condition);
		void setParentWidget(CMenuWidget* parent){parent_widget = parent;}
		void setInfoIconRight(const char * const IconName_Info_right);
		std::string getInfoIconRight(){return std::string(iconName_Info_right);}

		std::string lcd_text;
};

class CMenuSeparator : public CMenuItem
{
		int type;
		void init(	const int& Type,
				const neutrino_locale_t& lText,
				const std::string& sText);

	public:

		enum
		{
			EMPTY		= 0,
			LINE		= 1,
			STRING		= 2,
			ALIGN_CENTER	= 4,
			ALIGN_LEFT	= 8,
			ALIGN_RIGHT	= 16,
			SUB_HEAD	= 32 // description "SUB_HEAD" seems is misleading
		};


		CMenuSeparator(const int Type = 0, const neutrino_locale_t Text = NONEXISTANT_LOCALE, bool IsStatic = false);
		CMenuSeparator(const int Type, const std::string &Text, bool IsStatic = false);
		virtual ~CMenuSeparator(){}

		int paint(bool selected=false);
		int getHeight(void);
		int getWidth(void);

		bool isSelectable(void) const { return false; }
};

class CMenuForwarder : public CMenuItem
{
	std::string		actionKey;
	void init(	const std::string &OptionName,
			const neutrino_locale_t Name,
			const std::string *sOption,
			const char * const cOption,
			CMenuTarget* Target,
			const char * const ActionKey);

 protected:
	std::string	 	option_string;
	const std::string *	option_string_ptr;
	CMenuTarget *		jumpTarget;

	std::string getOption(void);

 public:

	CMenuForwarder(const neutrino_locale_t Text, const bool Active, const std::string &Option,
		       CMenuTarget* Target=NULL, const char * const ActionKey = NULL, const neutrino_msg_t DirectKey = RC_NOKEY,
		       const char * const IconName = NULL, const char * const IconName_Info_right = NULL, bool IsStatic = false);
	CMenuForwarder(const std::string & Text, const bool Active, const std::string &Option,
		       CMenuTarget* Target=NULL, const char * const ActionKey = NULL, const neutrino_msg_t DirectKey = RC_NOKEY,
		       const char * const IconName = NULL, const char * const IconName_Info_right = NULL, bool IsStatic = false);
	CMenuForwarder(const neutrino_locale_t Text, const bool Active = true, const char * const Option=NULL,
		       CMenuTarget* Target=NULL, const char * const ActionKey = NULL, const neutrino_msg_t DirectKey = RC_NOKEY,
		       const char * const IconName = NULL, const char * const IconName_Info_right = NULL, bool IsStatic = false);
	CMenuForwarder(const std::string & Text, const bool Active = true, const char * const Option=NULL,
		       CMenuTarget* Target=NULL, const char * const ActionKey = NULL, const neutrino_msg_t DirectKey = RC_NOKEY,
		       const char * const IconName = NULL, const char * const IconName_Info_right = NULL, bool IsStatic = false);

	virtual ~CMenuForwarder(){}

	int paint(bool selected=false);
	int getWidth(void);
	neutrino_locale_t getTextLocale() const {return name;}
	CMenuTarget* getTarget() const {return jumpTarget;}
	const char *getActionKey(){return actionKey.c_str();}
	void setActionKey(const std::string& ActionKey){actionKey = ActionKey;}

	int exec(CMenuTarget* parent);
	void setOption(const std::string &Option);
};

class CMenuDForwarder : public CMenuForwarder
{
 public:
	CMenuDForwarder(const neutrino_locale_t Text, const bool Active, const std::string &Option,
			CMenuTarget* Target=NULL, const char * const ActionKey = NULL, const neutrino_msg_t DirectKey = RC_NOKEY,
			const char * const IconName = NULL, const char * const IconName_Info_right = NULL)
			: CMenuForwarder(Text, Active, Option, Target, ActionKey, DirectKey, IconName, IconName_Info_right) { };
	CMenuDForwarder(const std::string & Text, const bool Active, const std::string &Option,
			CMenuTarget* Target=NULL, const char * const ActionKey = NULL, const neutrino_msg_t DirectKey = RC_NOKEY,
			const char * const IconName = NULL, const char * const IconName_Info_right = NULL)
			: CMenuForwarder(Text, Active, Option, Target, ActionKey, DirectKey, IconName, IconName_Info_right) { };
	CMenuDForwarder(const neutrino_locale_t Text, const bool Active=true, const char * const Option=NULL,
			CMenuTarget* Target=NULL, const char * const ActionKey = NULL, const neutrino_msg_t DirectKey = RC_NOKEY,
			const char * const IconName = NULL, const char * const IconName_Info_right = NULL)
			: CMenuForwarder(Text, Active, Option, Target, ActionKey, DirectKey, IconName, IconName_Info_right) { };
	CMenuDForwarder(const std::string & Text, const bool Active=true, const char * const Option=NULL,
			CMenuTarget* Target=NULL, const char * const ActionKey = NULL, const neutrino_msg_t DirectKey = RC_NOKEY,
			const char * const IconName = NULL, const char * const IconName_Info_right = NULL)
			: CMenuForwarder(Text, Active, Option, Target, ActionKey, DirectKey, IconName, IconName_Info_right) { };

	~CMenuDForwarder() { delete jumpTarget;  jumpTarget = NULL;}
};

class CAbstractMenuOptionChooser : public CMenuItem
{
	protected:
		int *	optionValue;

	public:
		CAbstractMenuOptionChooser(bool Active, const neutrino_msg_t DirectKey, const char * const IconName, const char *const IconName_Info_right = NULL, bool IsStatic = false) : CMenuItem(Active, DirectKey, IconName, IconName_Info_right, IsStatic)
		{
			optionValue = NULL;
		}
		~CAbstractMenuOptionChooser(){}
		sigc::signal<void> OnAfterChangeOption;
};

class CMenuOptionNumberChooser : public CAbstractMenuOptionChooser
{
private:
	int			lower_bound;
	int			upper_bound;

	int			display_offset;

	typedef struct localized_value_t
	{
		int			value;
		neutrino_locale_t	value_name;
	} localized_value_struct_t;
	std::vector<localized_value_t> 	localized;

	bool  			slider_on;
	bool  			numeric_input;
	CChangeObserver *	observ;
	std::string		numberFormat;
	std::string		(*numberFormatFunction)(int num);

	void			init(	const neutrino_locale_t& lName,
					const std::string &sName,
					int* const Option_Value,
					const int& min_value,
					const int& max_value,
					const int& print_offset,
					const int& special_value,
					const neutrino_locale_t& special_value_name,
					CChangeObserver * const Observ,
					bool sliderOn);

 public:
	CMenuOptionNumberChooser(const neutrino_locale_t name, int * const OptionValue, const bool Active,
				 const int min_value, const int max_value, CChangeObserver * const Observ = NULL,
				 const neutrino_msg_t DirectKey = RC_NOKEY, const char * const IconName = NULL,
				 const int print_offset = 0,
				 const int special_value = 0, const neutrino_locale_t special_value_name = NONEXISTANT_LOCALE, bool sliderOn = false );
	CMenuOptionNumberChooser(const std::string &name, int * const OptionValue, const bool Active,
				 const int min_value, const int max_value, CChangeObserver * const Observ = NULL,
				 const neutrino_msg_t DirectKey = RC_NOKEY, const char * const IconName = NULL,
				 const int print_offset = 0,
				 const int special_value = 0, const neutrino_locale_t special_value_name = NONEXISTANT_LOCALE, bool sliderOn = false );

	int paint(bool selected);

	int exec(CMenuTarget* parent);
	int isMenueOptionChooser(void) const{return 1;}
	int getWidth(void);
	void setNumberFormat(const std::string &format) { numberFormat = format; }
	void setNumberFormat(std::string (*fun)(int)) { numberFormatFunction = fun; }
	void setNumericInput(bool _numeric_input) { numeric_input = _numeric_input; }
	void setLocalizedValue(int special_value, neutrino_locale_t special_value_name)
	{
		localized_value_t loc;
		loc.value = special_value;
		loc.value_name = special_value_name;
		localized.push_back(loc);
	}
};

class CMenuOptionChooserOptions
{
	public:
		int               key;
		std::string       valname;
};

struct CMenuOptionChooserCompareItem
{
	static bool cmpToLower(const char a, const char b)
	{
		return tolower(a) < tolower(b);
	};

	bool operator() (const CMenuOptionChooserOptions * const c1, CMenuOptionChooserOptions * const c2)
	{
		return std::lexicographical_compare(c1->valname.begin(), c1->valname.end(), c2->valname.begin(), c2->valname.end(), cmpToLower);
	};
};

class CMenuOptionChooser : public CAbstractMenuOptionChooser
{
	public:
		struct keyval
		{
			const int key;
			const neutrino_locale_t value;
		};
		struct keyval_ext
		{
			int key;
			neutrino_locale_t value;
			const char *valname;
			keyval_ext & operator=(const keyval &p)
			{
				key = p.key;
				value = p.value;
				valname = NULL;
				return *this;
			}
		};

	private:
		std::vector<keyval_ext> options;
		std::vector<CMenuOptionChooserOptions*> option_chooser_options_v;
		size_t			number_of_options;
		CChangeObserver *	observ;
		bool			pulldown;
		bool                    optionsSort;

		void clearChooserOptions();
		void init(      const std::string &OptionName,
				const neutrino_locale_t Name,
				int * const OptionValue,
				const struct keyval * const Options,
				const struct keyval_ext * const OptionsExt,
				std::vector<keyval_ext> * v_Options,
				const size_t Number_Of_Options,
				CChangeObserver * const Observ,
				bool Pulldown,
				bool OptionsSort
		);

	public:
		CMenuOptionChooser(const neutrino_locale_t Name, int * const OptionValue, const struct keyval * const Options,
				const size_t Number_Of_Options, const bool Active = false, CChangeObserver * const Observ = NULL,
				const neutrino_msg_t DirectKey = RC_NOKEY, const char * const IconName = NULL,
				bool Pulldown = false, bool OptionsSort = false);
		CMenuOptionChooser(const neutrino_locale_t Name, int * const OptionValue, const struct keyval_ext * const Options,
				const size_t Number_Of_Options, const bool Active = false, CChangeObserver * const Observ = NULL,
				const neutrino_msg_t DirectKey = RC_NOKEY, const char * const IconName = NULL,
				bool Pulldown = false, bool OptionsSort = false);
		CMenuOptionChooser(const std::string &Name, int * const OptionValue, const struct keyval * const Options,
				const size_t Number_Of_Options, const bool Active = false, CChangeObserver * const Observ = NULL,
				const neutrino_msg_t DirectKey = RC_NOKEY, const char * const IconName = NULL,
				bool Pulldown = false, bool OptionsSort = false);
		CMenuOptionChooser(const std::string &Name, int * const OptionValue, const struct keyval_ext * const Options,
				const size_t Number_Of_Options, const bool Active = false, CChangeObserver * const Observ = NULL,
				const neutrino_msg_t DirectKey = RC_NOKEY, const char * const IconName = NULL,
				bool Pulldown = false, bool OptionsSort = false);
		CMenuOptionChooser(const neutrino_locale_t Name, int * const OptionValue, std::vector<keyval_ext> &Options,
				const bool Active = false, CChangeObserver * const Observ = NULL,
				const neutrino_msg_t DirectKey = RC_NOKEY, const char * const IconName = NULL,
				bool Pulldown = false, bool OptionsSort = false);
		CMenuOptionChooser(const std::string &Name, int * const OptionValue, std::vector<keyval_ext> &Options,
				const bool Active = false, CChangeObserver * const Observ = NULL,
				const neutrino_msg_t DirectKey = RC_NOKEY, const char * const IconName = NULL,
				bool Pulldown = false, bool OptionsSort = false);

		~CMenuOptionChooser();

		void setOption(const int newvalue);
		int getOption(void);
		int getWidth(void);
		void setOptions(const struct keyval * const Options, const unsigned Number_Of_Options);
		void setOptions(const struct keyval_ext * const Options, const unsigned Number_Of_Options);

		int paint(bool selected);

		int exec(CMenuTarget* parent);
		int isMenueOptionChooser(void) const{return 1;}
};

class CMenuOptionStringChooser : public CMenuItem
{
		std::string *		optionValuePtr;
		std::string	title;
		std::string	optionValue;
		std::vector<std::string> options;
		CChangeObserver *	observ;
		bool			pulldown;
		void init(      const std::string &OptionName,
				const neutrino_locale_t Name,
				std::string* pOptionValue,
				CChangeObserver * const Observ,
				bool Pulldown );
		bool 		hold_last_item;
	public:
		CMenuOptionStringChooser(const neutrino_locale_t Name, std::string* OptionValue, bool Active = false,
					 CChangeObserver* Observ = NULL, const neutrino_msg_t DirectKey = RC_NOKEY,
					 const char * const IconName = NULL, bool Pulldown = false);
		CMenuOptionStringChooser(const std::string &Name, std::string* OptionValue, bool Active = false,
					 CChangeObserver* Observ = NULL, const neutrino_msg_t DirectKey = RC_NOKEY,
					 const char * const IconName = NULL, bool Pulldown = false);

		~CMenuOptionStringChooser();

		void addOption(const std::string &value);
		void removeOptions(){options.clear();}
		void setOptions(std::vector<std::string> &vec) { options = vec; }
		void setTitle(std::string &Title);
		void setTitle(const neutrino_locale_t Title);
		int paint(bool selected);
		void sortOptions();
		int exec(CMenuTarget* parent);
		int isMenueOptionChooser(void) const{return 1;}
		void setOptionValue(std::string &val);
		std::string getOptionValue() { return *optionValuePtr; }
		sigc::signal<void> OnAfterChangeOption;
		void rememberLastItem(bool remember = true) {hold_last_item = remember;}
};

class CMenuGlobal
{
	public:
		std::vector<int> v_selected;
		
		CMenuGlobal();	
		~CMenuGlobal();
		
		static CMenuGlobal* getInstance();
};

class CMenuWidget : public CMenuTarget, public CComponentsSignals
{
	private: 
		mn_widget_id_t 		widget_index;
		CMenuGlobal		*mglobal;
		CComponentsDetailsLine	*details_line;
		CComponentsInfoBox	*info_box;
		int			hint_height;
		CComponentsHeader 	*header, *sub_header;
		CComponentsFooter 	*footer;
		std::string		subhead_text;
		int			w_pos_mode;
		unsigned int saveScreen_width ;
		unsigned int saveScreen_height;
		unsigned int saveScreen_y;
		unsigned int saveScreen_x;
	protected:
		std::string		nameString;

		CFrameBuffer		*frameBuffer;
		std::vector<CMenuItem*>	items;
		std::vector<int>	page_start;
		struct keyAction { std::string action; CMenuTarget *menue; };
		std::map<neutrino_msg_t, keyAction> keyActionMap;
		std::string		iconfile;

		int			min_width;
		int			mwidth_save;
		int			width;
		int			height;
		int			hheight; // header
		int			x;
		int			y;
		int			offx, offy;
		int			preselected;
		int			selected;
		int 			iconOffset;
		int			scrollbar_width;
		fb_pixel_t		*background;
		int			full_width, full_height;
		bool			savescreen;
		bool			has_hints; // is any items has hints
		bool			brief_hints;
		bool			hint_painted; // is hint painted

		int			footer_width;
		int			footer_height;
		int			fbutton_count;
		const struct button_label	*fbutton_labels;
		std::vector<button_label_cc> script_footer_buttons;
		bool script_footer_enabled;

		unsigned int		item_start_y;
		unsigned int		current_page;
		unsigned int		total_pages;
		bool			no_action;
		int			from_wizard;
		bool			close_on_standby;
		bool			fade;
		bool			washidden;
		int			nextShortcut;
		int			plugin_place;	// -1: none
		int			first_plugin;	// item with the line above the plugin rows, -1: no such rows
		int			open_count;	// how often the menu is open, one above the other
		/* Plugin rows taken out while the menu is open. One of them may
		   be running its plugin, so they stay until the menu is closed. */
		std::vector<CMenuItem*>	old_plugins;

		void Init(const std::string &NameString, const std::string & Icon, const int mwidth, const mn_widget_id_t &w_index);
		virtual void paintItems();
		void checkHints();
		void calcSize();
		void saveScreen();
		void restoreScreen();
		void setMenuPos(const int& menu_width);
		void initHeader();
		void initSubHeader();
		void removePlugins();
		void deleteOldPlugins();

	public:
		CMenuWidget();
		/* mwidth (minimum width) in percent of screen width */
		CMenuWidget(const std::string &Name, const std::string & Icon = "", const int mwidth = 30, const mn_widget_id_t &w_index = NO_WIDGET_ID);
		CMenuWidget(const neutrino_locale_t Name, const std::string & Icon = "", const int mwidth = 30, const mn_widget_id_t &w_index = NO_WIDGET_ID);
		~CMenuWidget();
		void ResetModules();
		void addItem(CMenuItem* menuItem, const bool defaultselected = false);
		
		enum 
		{
			BTN_TYPE_BACK	= 0,
			BTN_TYPE_CANCEL = 1,
			BTN_TYPE_NEXT	= 3,
			BTN_TYPE_NO	= -1
		};
		enum
		{
			BRIEF_HINT_NO	= 0,
			BRIEF_HINT_YES	= 1
		};
		void addIntroItems(neutrino_locale_t l_subhead_text = NONEXISTANT_LOCALE, neutrino_locale_t section_text = NONEXISTANT_LOCALE, int buttontype = BTN_TYPE_BACK, bool brief_hint = BRIEF_HINT_NO, bool separatorline = true);
		void addIntroItems(const std::string &s_subhead_text, neutrino_locale_t section_text = NONEXISTANT_LOCALE, int buttontype = BTN_TYPE_BACK, bool brief_hint = BRIEF_HINT_NO, bool separatorline = true);
		void setSubheadText(const std::string &s_subhead_text);
		void setSubheadText(neutrino_locale_t l_subhead_text);
		bool hasItem();
		void resetWidget(bool delete_items = false);
		void insertItem(const uint& item_id, CMenuItem* menuItem);
		void removeItem(const uint& item_id);
		int getItemId(CMenuItem *menuItem);
		int getItemId(const char *name);
		int getItemsCount()const{return (int)items.size();};
		CMenuItem* getItem(const uint& item_id);
		std::vector<CMenuItem*>& getItems() {return items;}
		virtual void paint();
		virtual void hide();
		virtual int exec(CMenuTarget* parent, const std::string & actionKey);
		virtual const char *getName();
		virtual void integratePlugins(int integration, const unsigned int shortcut=RC_NOKEY, bool enabled=true);
		/* For a menu that is kept while the plugins can be read anew: the
		   plugins of this place, one of PLUGIN_INTEGRATION_*, are its last
		   rows, taken from the plugin list whenever the menu opens. */
		void setPluginPlace(const int place) { plugin_place = place; }
		/* Takes them from the list now. Does nothing in a menu without a
		   place. */
		void refreshPlugins();
		void initSelectable();
		void setSelected(const int &Preselected){ selected = Preselected; };
		void setSelectedByName(const neutrino_locale_t &Locale);
		void setSelectedByName(const std::string &Name);
		int getSelected()const { return selected; };
		int getSelectedByName(const neutrino_locale_t &Locale);
		int getSelectedByName(const std::string &Name);
		void move(int xoff, int yoff);
		void setPos(int X, int Y);
		int getHeight() {calcSize(); return full_height;}
		int getFullWidth() {calcSize(); return full_width;}
		int getWidth() {calcSize(); return full_width - DETAILSLINE_WIDTH;}
		int getSelectedLine(void)const {return no_action ? -1 : selected;};
		void setWizardMode(int _from_wizard) { from_wizard = _from_wizard;};
		/* A standby that begins while the menu is open closes it with
		   RETURN_EXIT_ALL before it reads another key. Without this it
		   stays open, and the key that wakes the box acts on it. */
		void closeOnStandby(bool enable = true) { close_on_standby = enable; }
		void enableFade(bool _enable) { fade = _enable; };
		void enableSaveScreen(bool enable = true);
		void disableSaveScreen() {enableSaveScreen(false);}
		void paintHint(int num);
		void paintHint(){hint_painted = false;}
		enum 
		{
			MENU_POS_CENTER 	,
			MENU_POS_TOP_LEFT	,
			MENU_POS_TOP_RIGHT	,
			MENU_POS_BOTTOM_LEFT	,
			MENU_POS_BOTTOM_RIGHT	,

			MENU_POS_CUSTOM
		};
		void addKey(neutrino_msg_t key, CMenuTarget *menue, const std::string &action);
		void setFooter(const struct button_label *_fbutton_label, const int _fbutton_count, bool repaint = false);
		/* A footer of labels the menu owns a copy of, for the strings a
		   script hands over. */
		void setFooterButtons(const std::vector<button_label_cc> &buttons, bool repaint = false);

		void setNextShortcut(int sc) { nextShortcut = sc; };
		int getNextShortcut() { return nextShortcut; };
		bool gotAction() { return !no_action; };
		void setMenuPosMode(int pos_mode){w_pos_mode = pos_mode;}
};

class CPINProtection
{
	protected:
		std::string *validPIN;
		bool check();
		virtual CMenuTarget* getParent() = 0;
		neutrino_locale_t title, hint;
	public:
		CPINProtection(std::string &validpin): title( LOCALE_PINPROTECTION_HEAD),hint(NONEXISTANT_LOCALE)
		{ 
			validPIN = &validpin;
		};
		virtual ~CPINProtection(){}
		virtual void setTitle(neutrino_locale_t Title){title = Title;};
		virtual void setHint(neutrino_locale_t Hint){ hint = Hint;};
};

/* Asks the parental PIN for a view that guards itself when it opens; hint
   is the sentence the PIN window shows, saying what follows the PIN.
   RETURN_NONE when the PIN was given, else what the caller hands back:
   RETURN_EXIT_ALL when the PIN window was closed to leave every menu,
   RETURN_REPAINT when it was given up. */
int askParentalPin(const neutrino_locale_t hint);

class CZapProtection : public CPINProtection
{
	private:
		typedef std::pair<neutrino_msg_t, neutrino_msg_data_t> held_msg_t;
		///how many of these prompts are open, one over the other
		static int prompts_open;
		static t_channel_id asked_channel;
		static std::vector<held_msg_t> held_msgs;

	protected:
		virtual CMenuTarget* getParent() { return( NULL);};
	public:
		int	fsk;
		///whether the PIN was given; check() is true as well when none is needed any more
		bool	entered;
		///false for a channel beside the live one, whose lock status says nothing about it
		bool	live;

		CZapProtection(std::string &validpin, int	FSK, bool Live = true ) : CPINProtection(validpin)
		{
			fsk = FSK;
			entered = false;
			live = Live;
			title = LOCALE_PARENTALLOCK_HEAD;
		};
		bool check();
		///the live channel a prompt is open for, 0 while none is
		static t_channel_id askedChannel() { return asked_channel; }
		/**
		 * For a message that cannot be acted on under an open prompt: keeps
		 * it with its data and sends it again once the prompt has closed.
		 * false, and nothing kept, while none is open.
		 */
		static bool holdBack(neutrino_msg_t msg, neutrino_msg_data_t data);
		///Forgets a kept message that a later one has overtaken. Only for one without allocated data.
		static void dropHeld(neutrino_msg_t msg);
};

class CLockedMenuForwarder : public CMenuForwarder, public CPINProtection
{
	CMenuTarget* Parent;
	bool Ask;

	protected:
		virtual CMenuTarget* getParent(){ return Parent;};
	public:
		CLockedMenuForwarder(const neutrino_locale_t Text, std::string &_validPIN, bool ask=true, const bool Active=true, const char * const Option = NULL,
		                     CMenuTarget* Target=NULL, const char * const ActionKey = NULL,
		                     neutrino_msg_t DirectKey = RC_NOKEY, const char * const IconName = NULL, const char * const IconName_Info_right = NULL)

					: CMenuForwarder(Text, Active, Option, Target, ActionKey, DirectKey, IconName, IconName_Info_right) ,CPINProtection(_validPIN)
					{
						Ask = ask;
						//if we in ask mode then show NEUTRINO_ICON_SCRAMBLED as default info icon or no icon, 
						//but use always an info icon if defined in parameter 'IconName_Info_right'
						if (IconName_Info_right || ask)
							iconName_Info_right = IconName_Info_right ? IconName_Info_right : NEUTRINO_ICON_LOCK; 
					};

		virtual int exec(CMenuTarget* parent);
};

class CMenuSelectorTarget : public CMenuTarget
{
	public:
		CMenuSelectorTarget(int *select) {m_select = select;};
		int exec(CMenuTarget* parent, const std::string & actionKey);

	private:
		int *m_select;
};

class CMenuProgressbar : public CMenuItem
{
	private:
		CProgressBar scale;
		void init (const neutrino_locale_t Loc, const std::string & Text);
	public:

		CMenuProgressbar(const neutrino_locale_t Text);
		CMenuProgressbar(const std::string & Text);
		virtual ~CMenuProgressbar(){}

		int paint(bool selected=false);
		int getWidth(void);
		int getHeight(void);
		int exec(CMenuTarget *parent);
		CProgressBar *getScale() { return &scale; }
};

extern CMenuSeparator * const GenericMenuSeparator;
extern CMenuSeparator * const GenericMenuSeparatorLine;
extern CMenuForwarder * const GenericMenuBack;
extern CMenuForwarder * const GenericMenuNext;
extern CMenuForwarder * const GenericMenuCancel;

#endif
