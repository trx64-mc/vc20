-- TRX VC-20 core (T350 S11): the UltiMem (8 MB or 512 KB flash, 1 MB or 512 KB RAM, a block of 16 registers at $9FF0-$9FFF). Written for this project (TREX) from the
-- behaviour of VICE's src/vic20/cart/ultimem.c (GPL v2 or later); no code of it is used. Flash at 0 of the cartridge's window, RAM at 0x800000. `small` (CART_MAP b0)
-- is the 512 KB model (register 3 reads $12, the flash is a 29F040B and the bank registers' high bytes read 0), else the 8 MB one ($11, a S29GL064N).
-- Registers: 0 b7 off, b6 power cycle (here: a reset of the machine), b0 LED; 1 the configuration of RAM123 (b1:0), I/O-2 (b3:2), I/O-3 (b5:4): 0 off, 1 flash, 2 RAM read
-- only, 3 RAM; 2 the same for blocks 1, 2, 3, 5 (b1:0 ... b7:6); 3 the model; 4/5 RAM123 bank, 6/7 I/O bank, 8/9 block 1, 10/11 block 2, 12/13 block 3, 14/15 block 5
-- (low byte A20:A13, high byte A23:A21). With register 0 b7 set the registers are off; reads or writes at $9F55, $9FAA, $9F01 in this order switch them on.
library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity vc20_ultimem is
  port (
    clk, en, reset_n, pwr_clr, cena : in std_logic;
    small    : in  std_logic;
    bus_addr : in  std_logic_vector(15 downto 0);
    bus_wr_n : in  std_logic;
    bus_data : in  std_logic_vector(7 downto 0);
    acc      : out std_logic;
    fl       : out std_logic;
    a        : out std_logic_vector(23 downto 0);
    reg_rd   : out std_logic;
    reg_q    : out std_logic_vector(7 downto 0);
    soft_reset : out std_logic
  );
end entity;

architecture rtl of vc20_ultimem is
  type regs_t is array (0 to 15) of std_logic_vector(7 downto 0);
  constant RST : regs_t := (x"06", x"00", x"40", x"00", x"01", x"00", x"02", x"00", x"03", x"00", x"04", x"00", x"05", x"00", x"00", x"00");
  signal r : regs_t := RST;
  signal seq : unsigned(1 downto 0) := "00";
  signal wr, is_io2, is_io3, regs_on, in_regs : std_logic;
  signal off : unsigned(9 downto 0);
  signal m3 : std_logic_vector(7 downto 0);
begin
  wr <= not bus_wr_n;
  off <= unsigned(bus_addr(9 downto 0));
  is_io2 <= en when bus_addr(15 downto 10) = "100110" else '0';
  is_io3 <= en when bus_addr(15 downto 10) = "100111" else '0';
  regs_on <= not r(0)(7);
  in_regs <= '1' when bus_addr(9 downto 4) = "111111" else '0';
  reg_rd <= is_io3 and bus_wr_n and regs_on and in_regs;
  m3 <= x"12" when small = '1' else x"11";
  reg_q  <= m3 when bus_addr(3 downto 0) = x"3" else r(to_integer(unsigned(bus_addr(3 downto 0))));

  process (bus_addr, r, wr, en, small, regs_on, in_regs, is_io3, is_io2)
    variable st : std_logic_vector(1 downto 0);
    variable ad : std_logic_vector(23 downto 0);
    variable bk : std_logic_vector(10 downto 0);
    variable o13 : std_logic_vector(12 downto 0);
    variable ac, f, have : std_logic;
    variable ri : integer;
  begin
    ac := '0'; f := '0'; ad := (others => '0'); have := '0'; st := "00"; bk := (others => '0'); o13 := bus_addr(12 downto 0); ri := 14;
    if en = '1' then
      if bus_addr(15 downto 12) = "0000" and bus_addr(11 downto 10) /= "00" then st := r(1)(1 downto 0); ri := 4; have := '1';
      elsif bus_addr(15 downto 13) = "001" then st := r(2)(1 downto 0); ri := 8; have := '1';
      elsif bus_addr(15 downto 13) = "010" then st := r(2)(3 downto 2); ri := 10; have := '1';
      elsif bus_addr(15 downto 13) = "011" then st := r(2)(5 downto 4); ri := 12; have := '1';
      elsif bus_addr(15 downto 13) = "101" then st := r(2)(7 downto 6); ri := 14; have := '1';
      elsif is_io2 = '1' then st := r(1)(3 downto 2); ri := 6; have := '1'; o13 := "110" & bus_addr(9 downto 0);
      elsif is_io3 = '1' and in_regs = '0' then
        st := r(1)(5 downto 4); ri := 6; have := '1'; o13 := "111" & bus_addr(9 downto 0);
      end if;
    end if;
    if have = '1' and st /= "00" then
      bk := r(ri + 1)(2 downto 0) & r(ri);
      if st = "01" then
        ac := '1'; f := '1';
        ad := bk(10 downto 0) & o13;
        if small = '1' then ad(23 downto 19) := (others => '0'); else ad(23) := '0'; end if;
      elsif st = "10" and wr = '1' then
        ac := '0';
      else
        ac := '1';
        ad := bk(10 downto 0) & o13;
        if small = '1' then ad(23 downto 19) := (others => '0'); else ad(23 downto 20) := (others => '0'); end if;
        ad := std_logic_vector(unsigned(ad) + x"800000");
      end if;
    end if;
    acc <= ac; fl <= f; a <= ad;
  end process;

  process (clk)
    variable ix : integer;
    variable v : std_logic_vector(7 downto 0);
    variable ad : unsigned(9 downto 0);
  begin
    if rising_edge(clk) then
      soft_reset <= '0';
      ad := unsigned(bus_addr(9 downto 0));
      if pwr_clr = '1' or reset_n = '0' then
        r <= RST; seq <= "00";
      elsif cena = '1' and is_io3 = '1' then
        -- the access sequence that switches the registers on again, while they are off
        if regs_on = '0' then
          if ad = 16#355# then
            if seq = 0 then seq <= "01"; else seq <= "00"; end if;
          elsif ad = 16#3AA# then
            if seq = 1 then seq <= "10"; else seq <= "00"; end if;
          elsif ad = 16#301# then
            if seq = 2 then r(0)(7) <= '0'; end if;
            seq <= "00";
          elsif ad >= 16#300# then
            seq <= "00";
          end if;
        elsif wr = '1' and in_regs = '1' then
          ix := to_integer(unsigned(bus_addr(3 downto 0)));
          v := bus_data;
          case ix is
            when 0 => v := (v and x"C7") or x"06";
                      if v(6) = '1' then soft_reset <= '1'; v(6) := '0'; end if;
                      r(0) <= v;
            when 1 => r(1) <= v and x"3F";
            when 2 => r(2) <= v;
            when 3 => null;
            when 4 | 6 | 8 | 10 | 12 | 14 =>
              if ix /= 4 and small = '1' then v := v and x"3F"; end if;
              r(ix) <= v;
            when others =>                                    -- 5, 7, 9, 11, 13, 15: the high bytes
              if small = '1' and ix /= 5 then r(ix) <= x"00"; else r(ix) <= v and x"07"; end if;
          end case;
        end if;
      end if;
    end if;
  end process;
end architecture;
