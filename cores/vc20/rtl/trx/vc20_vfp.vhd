-- TRX VC-20 core (T350 S11): the Vic Flash Plugin (4 MB flash, 32 KB RAM, bank register at the even and configuration register at the odd addresses of $9800-$9BFF).
-- Written for this project (TREX) from the behaviour of VICE's src/vic20/cart/vic-fp.c (GPL v2 or later); no code of it is used. Flash at 0 of the cartridge's window,
-- RAM at 0x400000. Configuration register (write mask $F9): b7 the registers are off until a reset, b6 block 5 write protect (the reset value), b5 RAM instead of flash at
-- block 5, b4:3 = 01 RAM at $0400-$0FFF (8 KB mirror at +$2000 of the RAM), 11 RAM at block 1; b0 is A21. Blocks 2 and 3 are always RAM.
library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity vc20_vfp is
  port (
    clk, en, reset_n, pwr_clr, cena : in std_logic;
    bus_addr : in  std_logic_vector(15 downto 0);
    bus_wr_n : in  std_logic;
    bus_data : in  std_logic_vector(7 downto 0);
    acc      : out std_logic;
    fl       : out std_logic;
    a        : out std_logic_vector(23 downto 0);
    reg_rd   : out std_logic;
    reg_q    : out std_logic_vector(7 downto 0)
  );
end entity;

architecture rtl of vc20_vfp is
  signal bank : std_logic_vector(7 downto 0) := (others => '0');
  signal cfg  : std_logic_vector(7 downto 0) := x"40";
  signal wr, is_io2 : std_logic;
begin
  wr <= not bus_wr_n;
  is_io2 <= en when bus_addr(15 downto 10) = "100110" else '0';
  reg_rd <= is_io2 and bus_wr_n and not cfg(7);
  reg_q  <= cfg when bus_addr(0) = '1' else bank;

  process (bus_addr, cfg, bank, wr, en)
    variable ad : std_logic_vector(23 downto 0);
    variable ac, f : std_logic;
  begin
    ac := '0'; f := '0'; ad := (others => '0');
    if en = '1' then
      if bus_addr(15 downto 12) = "0000" and bus_addr(11 downto 10) /= "00" then          -- RAM123 at RAM + $2000
        if cfg(4 downto 3) = "01" then ac := '1'; ad := x"40" & "001" & bus_addr(12 downto 0); end if;
      elsif bus_addr(15 downto 13) = "001" then                                            -- block 1
        if cfg(4 downto 3) = "11" then ac := '1'; ad := x"40" & "0" & bus_addr(14 downto 0); end if;
      elsif bus_addr(15 downto 14) = "01" then                                             -- blocks 2 and 3
        ac := '1'; ad := x"40" & "0" & bus_addr(14 downto 0);
      elsif bus_addr(15 downto 13) = "101" then                                            -- block 5
        if wr = '0' or cfg(6) = '0' then
          ac := '1';
          if cfg(5) = '1' then ad := x"40" & "000" & bus_addr(12 downto 0);
          else f := '1'; ad := "00" & cfg(0) & bank & bus_addr(12 downto 0); end if;
        end if;
      end if;
    end if;
    acc <= ac; fl <= f; a <= ad;
  end process;

  process (clk)
  begin
    if rising_edge(clk) then
      if pwr_clr = '1' or reset_n = '0' then
        bank <= (others => '0'); cfg <= x"40";
      elsif cena = '1' and is_io2 = '1' and wr = '1' and cfg(7) = '0' then
        if bus_addr(0) = '1' then cfg <= bus_data and x"F9"; else bank <= bus_data; end if;
      end if;
    end if;
  end process;
end architecture;
